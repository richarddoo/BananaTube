// BananaTube Phase 6 - read-only third-party metadata (Return YouTube Dislike + DeArrow title branding).
// Original implementation; only public read-only endpoints are contacted, with no account, cookies or voting.
// Data sources: returnyoutubedislike.com and sponsor.ajay.app / DeArrow (community data CC BY-NC-SA 4.0).
#include "extras.h"
#include "common.h"
#include "json_min.h"
#include "sponsorblock.h"
#include <curl/curl.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr long long CACHE_TTL_SEC = 24 * 3600;
constexpr long long FAIL_BACKOFF_MS = 5 * 60 * 1000;
constexpr size_t MAX_RESPONSE = 2 * 1024 * 1024;
constexpr const char* UA = "BananaTube/0.4 (RG DS Plus; read-only metadata client)";
constexpr const char* RYD_URL = "https://returnyoutubedislikeapi.com/votes?videoId=";
constexpr const char* DEARROW_URL = "https://sponsor.ajay.app/api/branding/";

void mkdirP(const std::string& path)
{
	std::string cur;
	for (size_t i = 0; i < path.size(); i++)
	{
		cur += path[i];
		if (path[i] == '/' && cur.size() > 1) mkdir(cur.c_str(), 0777);
	}
	if (!cur.empty()) mkdir(cur.c_str(), 0777);
}

struct WriteCtx
{
	std::string data;
	bool overflow = false;
};

size_t writeCb(char* p, size_t s, size_t n, void* ud)
{
	auto* w = (WriteCtx*)ud;
	size_t len = s * n;
	if (w->data.size() + len > MAX_RESPONSE) { w->overflow = true; return 0; }
	w->data.append(p, len);
	return len;
}

struct XferCtx
{
	uint64_t gen;
	const std::atomic<uint64_t>* cancel;
};

int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* x = (XferCtx*)ud;
	return x->cancel->load() != x->gen ? 1 : 0;
}

std::string cleanTitle(const std::string& in)
{
	std::string out;
	out.reserve(in.size());
	bool lastSpace = false;
	for (char c : in)
	{
		if (c == '>') continue; // DeArrow formatting marker; client does not apply its casing formatter
		unsigned char u = (unsigned char)c;
		if (u < 0x20 || u == 0x7f) c = ' ';
		if (c == ' ')
		{
			if (!out.empty() && !lastSpace) { out += ' '; lastSpace = true; }
		}
		else { out += c; lastSpace = false; }
	}
	while (!out.empty() && out.back() == ' ') out.pop_back();
	if (out.size() > 300)
	{
		out.resize(300);
		while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
	}
	return out;
}

} // namespace

ExtrasService::ExtrasService()
{
	worker_ = std::thread(&ExtrasService::workerLoop, this);
}

ExtrasService::~ExtrasService()
{
	shutdown();
}

void ExtrasService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
		hasJob_ = false;
		cancelGen_.fetch_add(1);
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
}

std::string ExtrasService::cacheFilePath(const std::string& stateDir, const std::string& videoId)
{
	if (stateDir.empty() || !btValidVideoId(videoId)) return "";
	return stateDir + "/cache/extras/" + videoId + ".txt";
}

void ExtrasService::request(const std::string& videoId, const std::string& stateDir, bool wantRyd, bool wantDeArrow)
{
	if (!btValidVideoId(videoId) || stateDir.empty() || (!wantRyd && !wantDeArrow)) return;
	bool enqueue = false;
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		Entry& e = entries_[videoId];
		uint64_t bump = 0;
		if (cacheChecked_.insert(videoId).second)
		{
			Entry ce;
			if (loadCache(cacheFilePath(stateDir, videoId), ce))
			{
				if (!e.rydTried && ce.rydTried) { e.rydTried = true; e.ryd = ce.ryd; bump++; }
				if (!e.deTried && ce.deTried) { e.deTried = true; e.deTitle = ce.deTitle; bump++; }
			}
		}
		bool needR = wantRyd && !e.rydTried;
		bool needD = wantDeArrow && !e.deTried;
		if (bump) version_.fetch_add(bump);
		if (!needR && !needD) return;
		long long now = btNowMs();
		if (e.failAt && now < e.failAt) return;
		if (busy_ && busyId_ == videoId) return;
		if (hasJob_ && job_.videoId == videoId)
		{
			job_.wantRyd = job_.wantRyd || needR;
			job_.wantDeArrow = job_.wantDeArrow || needD;
			return;
		}
		Job j;
		j.videoId = videoId;
		j.stateDir = stateDir;
		j.wantRyd = needR;
		j.wantDeArrow = needD;
		j.gen = ++jobGen_;
		job_ = j;
		hasJob_ = true;
		cancelGen_.store(j.gen);
		enqueue = true;
	}
	if (enqueue) cv_.notify_all();
}

RydInfo ExtrasService::ryd(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	auto it = entries_.find(videoId);
	return it != entries_.end() ? it->second.ryd : RydInfo{};
}

std::string ExtrasService::deTitle(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	auto it = entries_.find(videoId);
	return it != entries_.end() ? it->second.deTitle : "";
}

bool ExtrasService::rydTried(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	auto it = entries_.find(videoId);
	return it != entries_.end() && it->second.rydTried;
}

bool ExtrasService::deTried(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	auto it = entries_.find(videoId);
	return it != entries_.end() && it->second.deTried;
}

bool ExtrasService::httpGet(const std::string& url, std::string& body, long& code, uint64_t gen, std::string& err)
{
	CURL* c = curl_easy_init();
	if (!c) { err = "curl init failed"; return false; }
	WriteCtx ctx;
	XferCtx xc{gen, &cancelGen_};
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, "Accept: application/json");
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, UA);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 8L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &xc);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
	CURLcode rc = curl_easy_perform(c);
	code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (cancelGen_.load() != gen) { err = "cancelled"; return false; }
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (ctx.overflow) { err = "response too large"; return false; }
	body = std::move(ctx.data);
	return true;
}

RydInfo ExtrasService::parseRyd(const std::string& body)
{
	RydInfo info;
	JsonValue root;
	std::string perr;
	if (!btParseJson(body, root, perr) || root.type != JsonValue::Object) return info;
	const JsonValue* l = root.get("likes");
	const JsonValue* d = root.get("dislikes");
	if (!l || l->type != JsonValue::Number || !d || d->type != JsonValue::Number) return info;
	double likes = l->num, dislikes = d->num, rating = root.getNum("rating", 0.0);
	if (!std::isfinite(likes) || !std::isfinite(dislikes) || !std::isfinite(rating) || likes < 0 || dislikes < 0) return info;
	info.ok = true;
	info.likes = (long long)llround(likes);
	info.dislikes = (long long)llround(dislikes);
	info.rating = rating;
	return info;
}

std::string ExtrasService::parseDeArrow(const std::string& body, const std::string& videoId)
{
	JsonValue root;
	std::string perr;
	if (!btParseJson(body, root, perr) || root.type != JsonValue::Object) return "";
	// Privacy-prefixed response is an object keyed by video IDs; also accept a direct ?videoID= response.
	const JsonValue* v = root.get(videoId.c_str());
	if (!v && root.get("titles")) v = &root;
	if (!v || v->type != JsonValue::Object) return "";
	const JsonValue* titles = v->get("titles");
	if (!titles || titles->type != JsonValue::Array || titles->arr.empty()) return "";
	const JsonValue& best = titles->arr[0];
	if (best.type != JsonValue::Object) return "";
	const std::string* title = best.getStr("title");
	if (!title || title->empty()) return "";
	if (best.getBool("original", false)) return "";
	bool locked = best.getBool("locked", false);
	double votes = best.getNum("votes", -1e9);
	if (!locked && votes < 0) return ""; // downvoted and not locked: keep original
	return cleanTitle(*title);
}

bool ExtrasService::loadCache(const std::string& path, Entry& e)
{
	if (path.empty()) return false;
	struct stat st{};
	if (stat(path.c_str(), &st) != 0) return false;
	long long now = (long long)time(nullptr);
	if (now - (long long)st.st_mtime > CACHE_TTL_SEC || now - (long long)st.st_mtime < -86400) return false;
	std::ifstream f(path);
	if (!f) return false;
	Entry r;
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "ryd_tried") r.rydTried = v == "1";
		else if (k == "ryd_ok") r.ryd.ok = v == "1";
		else if (k == "likes") r.ryd.likes = atoll(v.c_str());
		else if (k == "dislikes") r.ryd.dislikes = atoll(v.c_str());
		else if (k == "rating") r.ryd.rating = atof(v.c_str());
		else if (k == "de_tried") r.deTried = v == "1";
		else if (k == "de_title") r.deTitle = v;
	}
	if (!r.rydTried && !r.deTried) return false;
	if (!r.ryd.ok) r.ryd = RydInfo{};
	e = r;
	return true;
}

void ExtrasService::writeCache(const std::string& path, const Entry& e)
{
	if (path.empty()) return;
	mkdirP(path.substr(0, path.rfind('/')));
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return;
	fprintf(f, "# bt extras v1\n");
	fprintf(f, "ryd_tried=%d\nryd_ok=%d\nlikes=%lld\ndislikes=%lld\nrating=%.6f\n",
	        e.rydTried ? 1 : 0, e.ryd.ok ? 1 : 0, e.ryd.likes, e.ryd.dislikes, e.ryd.rating);
	std::string t = e.deTitle;
	for (char& c : t) if (c == '\n' || c == '\r') c = ' ';
	fprintf(f, "de_tried=%d\nde_title=%s\n", e.deTried ? 1 : 0, t.c_str());
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

void ExtrasService::trimCache(const std::string& dir, long long now, const std::string& keep)
{
	DIR* d = opendir(dir.c_str());
	if (!d) return;
	struct E { std::string p, name; long long mt, sz; };
	std::vector<E> es;
	long long total = 0;
	dirent* de;
	while ((de = readdir(d)))
	{
		if (de->d_name[0] == '.' || strstr(de->d_name, ".tmp")) continue;
		std::string p = dir + "/" + de->d_name;
		struct stat st{};
		if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
		if (st.st_mtime < now - 7 * 86400 && de->d_name != keep) { unlink(p.c_str()); continue; }
		es.push_back({p, de->d_name, (long long)st.st_mtime, (long long)st.st_size});
		total += st.st_size;
	}
	closedir(d);
	std::sort(es.begin(), es.end(), [](const E& a, const E& b) { return a.mt < b.mt; });
	const size_t MAX_FILES = 200;
	const long long MAX_BYTES = 2ll * 1024 * 1024;
	while (es.size() > MAX_FILES || total > MAX_BYTES)
	{
		auto it = es.begin();
		while (it != es.end() && it->name == keep) ++it;
		if (it == es.end()) break;
		total -= it->sz;
		unlink(it->p.c_str());
		es.erase(it);
	}
}

ExtrasService::Entry ExtrasService::fetchEntry(const Job& job, bool& netFail)
{
	Entry e;
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = entries_.find(job.videoId);
		if (it != entries_.end()) e = it->second;
	}
	netFail = false;
	long long t0 = btNowMs();
	if (job.wantRyd)
	{
		std::string body, err;
		long code = 0;
		bool got = httpGet(std::string(RYD_URL) + job.videoId, body, code, job.gen, err);
		if (cancelGen_.load() != job.gen) return Entry{};
		if (got && code == 200)
		{
			RydInfo ri = parseRyd(body);
			if (ri.ok)
			{
				e.ryd = ri;
				e.rydTried = true;
				btLog("extras: ryd %s likes=%lld dislikes=%lld rating=%.2f (%lld ms)", job.videoId.c_str(),
				      ri.likes, ri.dislikes, ri.rating, btNowMs() - t0);
			}
			else
			{
				e.ryd = RydInfo{};
				e.rydTried = true;
				btLog("extras: ryd %s unusable response (%lld ms)", job.videoId.c_str(), btNowMs() - t0);
			}
		}
		else if (got && code == 404)
		{
			e.ryd = RydInfo{};
			e.rydTried = true;
			btLog("extras: ryd %s no data (HTTP 404)", job.videoId.c_str());
		}
		else
		{
			netFail = true;
			btLog("extras: ryd %s failed: %s", job.videoId.c_str(), got ? ("HTTP " + std::to_string(code)).c_str() : err.c_str());
		}
	}
	if (job.wantDeArrow)
	{
		std::string url = std::string(DEARROW_URL) + SponsorBlockService::hashPrefix(job.videoId, 4);
		std::string body, err;
		long code = 0;
		bool got = httpGet(url, body, code, job.gen, err);
		if (cancelGen_.load() != job.gen) return Entry{};
		if (got && code == 200)
		{
			std::string t = parseDeArrow(body, job.videoId);
			e.deTried = true;
			e.deTitle = t;
			if (t.empty()) btLog("extras: dearrow %s no custom title (%lld ms)", job.videoId.c_str(), btNowMs() - t0);
			else btLog("extras: dearrow %s custom title (len=%zu, %lld ms)", job.videoId.c_str(), t.size(), btNowMs() - t0);
		}
		else if (got && code == 404)
		{
			e.deTried = true;
			e.deTitle.clear();
			btLog("extras: dearrow %s no data (HTTP 404)", job.videoId.c_str());
		}
		else
		{
			netFail = true;
			btLog("extras: dearrow %s failed: %s", job.videoId.c_str(), got ? ("HTTP " + std::to_string(code)).c_str() : err.c_str());
		}
	}
	return e;
}

void ExtrasService::workerLoop()
{
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || hasJob_; });
			if (stop_) break;
			hasJob_ = false;
			job = job_;
			busy_ = true;
			busyId_ = job.videoId;
		}
		bool netFail = false;
		Entry fetched = fetchEntry(job, netFail);
		bool canceled = cancelGen_.load() != job.gen;
		std::string cachePath;
		Entry snapshot;
		bool haveSnapshot = false;
		{
			std::lock_guard<std::mutex> g(m_);
			if (!canceled)
			{
				Entry& e = entries_[job.videoId];
				if (job.wantRyd && fetched.rydTried) { e.rydTried = true; e.ryd = fetched.ryd; }
				if (job.wantDeArrow && fetched.deTried) { e.deTried = true; e.deTitle = fetched.deTitle; }
				e.failAt = netFail ? btNowMs() + FAIL_BACKOFF_MS : 0;
				if (e.rydTried || e.deTried)
				{
					cachePath = cacheFilePath(job.stateDir, job.videoId);
					snapshot = e;
					haveSnapshot = true;
				}
				version_.fetch_add(1);
			}
			busy_ = false;
			busyId_.clear();
		}
		if (!canceled && haveSnapshot && !cachePath.empty())
		{
			writeCache(cachePath, snapshot);
			size_t slash = cachePath.rfind('/');
			std::string dir = slash == std::string::npos ? "." : cachePath.substr(0, slash);
			std::string keep = slash == std::string::npos ? cachePath : cachePath.substr(slash + 1);
			trimCache(dir, (long long)time(nullptr), keep);
		}
	}
}
