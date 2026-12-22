// BananaTube Phase 4 - SponsorBlock read-only API client, cache and skip engine.
// Attribution: SponsorBlock API/data (https://sponsor.ajay.app) (c) SponsorBlock contributors,
// licensed CC BY-NC-SA 4.0 (https://creativecommons.org/licenses/by-nc-sa/4.0/). BananaTube is not
// affiliated with or endorsed by SponsorBlock. Only read-only GET requests are made.
#include "sponsorblock.h"
#include "common.h"
#include "json_min.h"
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

const char* const kSbCatNames[SB_CAT_COUNT] = {"Sponsor", "Self-promotion", "Interaction", "Intro", "Outro", "Preview", "Filler"};
const char* const kSbCatKeys[SB_CAT_COUNT] = {"sponsor", "selfpromo", "interaction", "intro", "outro", "preview", "filler"};

namespace {

constexpr long long CACHE_TTL_OK = 24 * 3600;
constexpr long long CACHE_TTL_NONE = 6 * 3600;
constexpr long long FAIL_BACKOFF_SEC = 300;       // in-memory retry guard after a failed lookup
constexpr size_t MAX_RESPONSE = 262144;           // 256 KiB safety cap (8-char prefix responses are ~1-2 KiB)
constexpr size_t MAX_SEGMENTS = 500;
constexpr const char* UA = "BananaTube/0.2 (RG DS Plus; SponsorBlock read-only client)";
// URL-encoded JSON arrays required by the API:
// categories=["sponsor","selfpromo","interaction","intro","outro","preview","filler"]
// actionTypes=["skip"]
constexpr const char* SB_QUERY =
	"categories=%5B%22sponsor%22%2C%22selfpromo%22%2C%22interaction%22%2C%22intro%22%2C%22outro%22%2C%22preview%22%2C%22filler%22%5D"
	"&actionTypes=%5B%22skip%22%5D&trimUUIDs=true";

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

int catIndex(const std::string& name)
{
	for (int i = 0; i < SB_CAT_COUNT; i++)
		if (name == kSbCatKeys[i]) return i;
	return -1;
}

// ---------- SHA-256 (for the SponsorBlock privacy hash prefix) ----------
struct Sha256
{
	uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	uint64_t len = 0;
	uint8_t buf[64];
	size_t bl = 0;

	static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
	void block(const uint8_t* p)
	{
		static const uint32_t k[64] = {
			0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
			0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
			0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
			0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
			0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
			0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
			0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
			0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
		uint32_t w[64];
		for (int i = 0; i < 16; i++)
			w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
		for (int i = 16; i < 64; i++)
		{
			uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
			uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
			w[i] = w[i - 16] + s0 + w[i - 7] + s1;
		}
		uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
		for (int i = 0; i < 64; i++)
		{
			uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
			uint32_t ch = (e & f) ^ (~e & g);
			uint32_t t1 = hh + S1 + ch + k[i] + w[i];
			uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
			uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
			uint32_t t2 = S0 + maj;
			hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
	}
	void update(const uint8_t* p, size_t n)
	{
		len += n;
		while (n > 0)
		{
			size_t take = std::min(n, sizeof(buf) - bl);
			memcpy(buf + bl, p, take);
			bl += take; p += take; n -= take;
			if (bl == 64) { block(buf); bl = 0; }
		}
	}
	std::string hex()
	{
		uint64_t bits = len * 8;
		uint8_t pad = 0x80;
		update(&pad, 1);
		uint8_t zero = 0;
		while (bl != 56) update(&zero, 1);
		uint8_t lb[8];
		for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - i * 8));
		// write length directly, bypassing len accounting
		memcpy(buf + bl, lb, 8);
		block(buf);
		char out[65];
		for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", h[i]);
		return std::string(out, 64);
	}
};

struct CurlBuf
{
	std::string data;
	bool overflow = false;
};

size_t curlWrite(char* ptr, size_t size, size_t nitems, void* ud)
{
	auto* b = (CurlBuf*)ud;
	size_t n = size * nitems;
	if (b->data.size() + n > MAX_RESPONSE) { b->overflow = true; return 0; }
	b->data.append(ptr, n);
	return n;
}

struct XferCtx
{
	uint64_t gen;
	const std::atomic<uint64_t>* cancelGen;
};

int curlXferCtx(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* x = (XferCtx*)ud;
	return x->cancelGen->load() != x->gen ? 1 : 0;
}

bool parseResponse(const std::string& body, const std::string& videoId, std::vector<SbSegment>& out, std::string& err)
{
	JsonValue root;
	if (!btParseJson(body, root, err))
	{
		err = "invalid SponsorBlock JSON: " + err;
		return false;
	}
	if (root.type != JsonValue::Array)
	{
		err = "unexpected SponsorBlock response";
		return false;
	}
	const JsonValue* entries[2] = {nullptr, nullptr};
	int n = 0;
	for (const auto& e : root.arr)
	{
		const JsonValue* segs = e.get("segments");
		if (segs && segs->type == JsonValue::Array && n < 2) entries[n++] = &e;
	}
	const JsonValue* chosen = nullptr;
	for (int i = 0; i < n; i++)
	{
		const std::string* vid = entries[i]->getStr("videoID");
		if (vid && *vid == videoId) { chosen = entries[i]; break; }
	}
	if (!chosen)
	{
		out.clear();
		return true; // prefix collision without this video: no segments
	}
	const JsonValue* segs = chosen->get("segments");
	if (!segs || segs->type != JsonValue::Array)
	{
		err = "SponsorBlock entry has no segments";
		return false;
	}
	std::vector<SbSegment> res;
	for (const auto& s : segs->arr)
	{
		if (res.size() >= MAX_SEGMENTS) break;
		const std::string* cat = s.getStr("category");
		const std::string* act = s.getStr("actionType");
		if (!cat || !act || *act != "skip") continue;
		int ci = catIndex(*cat);
		if (ci < 0) continue; // full/exclusive_access/hook/music_offtopic/poi/chapter etc. are not auto-skipped
		const JsonValue* range = s.get("segment");
		if (!range || range->type != JsonValue::Array || range->arr.size() < 2) continue;
		if (range->arr[0].type != JsonValue::Number || range->arr[1].type != JsonValue::Number) continue;
		double a = range->arr[0].num, b = range->arr[1].num;
		if (!std::isfinite(a) || !std::isfinite(b) || a < 0 || b <= a + 0.05) continue;
		const std::string* uuid = s.getStr("UUID");
		SbSegment seg;
		seg.start = a;
		seg.end = b;
		seg.cat = ci;
		if (uuid)
		{
			// The UUID is only a display/lookup token stored one per cache line: keep it to [A-Za-z0-9_-].
			for (unsigned char c : *uuid)
			{
				if (!(isalnum(c) || c == '-' || c == '_')) continue;
				seg.uuid += (char)c;
				if (seg.uuid.size() >= 64) break;
			}
		}
		res.push_back(std::move(seg));
	}
	std::sort(res.begin(), res.end(), [](const SbSegment& x, const SbSegment& y) {
		return x.start < y.start || (x.start == y.start && x.end < y.end);
	});
	out = std::move(res);
	return true;
}

} // namespace

const char* const* sbCatNames() { return kSbCatNames; }

std::string SponsorBlockService::hashPrefix(const std::string& videoId, int hexChars)
{
	Sha256 s;
	s.update((const uint8_t*)videoId.data(), videoId.size());
	std::string h = s.hex();
	if (hexChars < 4) hexChars = 4;
	if (hexChars > 32) hexChars = 32;
	return h.substr(0, (size_t)hexChars);
}

std::string SponsorBlockService::cacheFilePath(const std::string& stateDir, const std::string& videoId)
{
	if (stateDir.empty() || !btValidVideoId(videoId)) return "";
	return stateDir + "/cache/sponsorblock/" + videoId + ".sbtxt";
}

SponsorBlockService::SponsorBlockService()
{
	worker_ = std::thread(&SponsorBlockService::workerLoop, this);
}

SponsorBlockService::~SponsorBlockService()
{
	shutdown();
}

void SponsorBlockService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
		cancelGen_.fetch_add(1);
		hasJob_ = false;
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
}

std::string SponsorBlockService::currentVideoId() const
{
	std::lock_guard<std::mutex> g(m_);
	return curVideo_;
}

std::string SponsorBlockService::error() const
{
	std::lock_guard<std::mutex> g(m_);
	return error_;
}

std::vector<SbSegment> SponsorBlockService::segmentsCopy() const
{
	std::lock_guard<std::mutex> g(m_);
	return segments_;
}

bool SponsorBlockService::loadCacheFile(const std::string& path, long long now, bool& none, std::vector<SbSegment>& out) const
{
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	char line[512];
	if (!fgets(line, sizeof line, f)) { fclose(f); return false; }
	long long ts = 0;
	char kind[16] = {0};
	int count = 0;
	if (sscanf(line, "v1 %lld %15s %d", &ts, kind, &count) != 3) { fclose(f); return false; }
	bool isNone = strcmp(kind, "none") == 0;
	long long age = now - ts;
	if (age < -300 || age > (isNone ? CACHE_TTL_NONE : CACHE_TTL_OK)) { fclose(f); return false; }
	if (isNone)
	{
		none = true;
		out.clear();
		fclose(f);
		return true;
	}
	if (strcmp(kind, "ok") != 0 || count < 0 || count > (int)MAX_SEGMENTS) { fclose(f); return false; }
	std::vector<SbSegment> res;
	while ((int)res.size() < count && fgets(line, sizeof line, f))
	{
		size_t l = strlen(line);
		while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
		// cat|action|start|end|uuid
		char* p = line;
		char* b1 = strchr(p, '|'); if (!b1) continue; *b1 = 0;
		char* b2 = strchr(b1 + 1, '|'); if (!b2) continue; *b2 = 0;
		char* b3 = strchr(b2 + 1, '|'); if (!b3) continue; *b3 = 0;
		char* b4 = strchr(b3 + 1, '|'); if (!b4) continue; *b4 = 0;
		int ci = atoi(p);
		if (ci < 0 || ci >= SB_CAT_COUNT || strcmp(b1 + 1, "skip") != 0) continue;
		double a = atof(b2 + 1), b = atof(b3 + 1);
		if (!std::isfinite(a) || !std::isfinite(b) || a < 0 || b <= a + 0.05) continue;
		SbSegment s;
		s.start = a; s.end = b; s.cat = ci; s.uuid = b4 + 1;
		res.push_back(std::move(s));
	}
	fclose(f);
	if (res.empty())
	{
		none = true;
		out.clear();
		return true;
	}
	none = false;
	out = std::move(res);
	return true;
}

void SponsorBlockService::writeCacheFile(const std::string& path, const std::vector<SbSegment>& segs) const
{
	mkdirP(path.substr(0, path.rfind('/')));
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return;
	long long now = (long long)time(nullptr);
	if (segs.empty())
	{
		fprintf(f, "v1 %lld none 0\n", now);
	}
	else
	{
		fprintf(f, "v1 %lld ok %zu\n", now, segs.size());
		for (const auto& s : segs)
			fprintf(f, "%d|skip|%.3f|%.3f|%s\n", s.cat, s.start, s.end, s.uuid.c_str());
	}
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

void SponsorBlockService::trimCache(const std::string& dir, long long now, const std::string& keep) const
{
	DIR* d = opendir(dir.c_str());
	if (!d) return;
	struct Entry { std::string path; long long mtime; long long size; };
	std::vector<Entry> es;
	long long total = 0;
	struct dirent* e;
	while ((e = readdir(d)))
	{
		std::string n = e->d_name;
		if (n.size() < 7 || n.compare(n.size() - 6, 6, ".sbtxt") != 0) continue;
		std::string p = dir + "/" + n;
		struct stat st{};
		if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
		if (st.st_mtime < now - 7 * 86400)
		{
			unlink(p.c_str());
			continue;
		}
		es.push_back(Entry{p, (long long)st.st_mtime, (long long)st.st_size});
		total += st.st_size;
	}
	closedir(d);
	std::sort(es.begin(), es.end(), [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
	const size_t MAX_FILES = 200;
	const long long MAX_BYTES = 2 * 1024 * 1024;
	while ((int)es.size() > (int)MAX_FILES || total > MAX_BYTES)
	{
		bool removed = false;
		for (size_t i = 0; i < es.size(); i++)
		{
			if (es[i].path == keep) continue;
			total -= es[i].size;
			unlink(es[i].path.c_str());
			es.erase(es.begin() + (long)i);
			removed = true;
			break;
		}
		if (!removed) break;
	}
}

void SponsorBlockService::publish(uint64_t gen, Status st, std::vector<SbSegment>&& segs, const std::string& err, bool cached)
{
	std::lock_guard<std::mutex> g(m_);
	if (gen != jobGen_ || stop_) return;
	segments_ = std::move(segs);
	error_ = err;
	fromCache_.store(cached);
	status_.store(st);
	if (st == Failed)
	{
		lastFailVideo_ = jobVideo_;
		lastFailAt_ = (long long)time(nullptr);
	}
	version_.fetch_add(1);
}

void SponsorBlockService::request(const std::string& videoId, const std::string& stateDir)
{
	if (!btValidVideoId(videoId) || stateDir.empty()) return;
	long long now = (long long)time(nullptr);
	std::unique_lock<std::mutex> lk(m_);
	std::string dir = stateDir + "/cache/sponsorblock";
	std::string path = dir + "/" + videoId + ".sbtxt";
	if (curVideo_ != videoId)
	{
		curVideo_ = videoId;
		error_.clear();
		segments_.clear();
		fromCache_.store(false);
		bool none = false;
		std::vector<SbSegment> cached;
		if (loadCacheFile(path, now, none, cached))
		{
			fromCache_.store(true);
			segments_ = std::move(cached);
			error_.clear();
			status_.store(none ? Empty : Ready);
			jobGen_++;
			cancelGen_.store(jobGen_); // cancel any in-flight lookup for the previous video
			version_.fetch_add(1);
			return;
		}
		if (lastFailVideo_ == videoId && now - lastFailAt_ < FAIL_BACKOFF_SEC)
		{
			error_ = "lookup failed recently";
			status_.store(Failed);
			jobGen_++;
			cancelGen_.store(jobGen_);
			version_.fetch_add(1);
			return;
		}
		jobVideo_ = videoId;
		jobDir_ = stateDir;
		uint64_t gen = ++jobGen_;
		cancelGen_.store(gen);
		hasJob_ = true;
		status_.store(Fetching);
		error_.clear();
		lk.unlock();
		cv_.notify_all();
		return;
	}
	// Same video: reuse ready/empty/fetching result. Allow retry after a failure once the backoff elapsed.
	if (status_.load() == Failed && now - lastFailAt_ >= FAIL_BACKOFF_SEC)
	{
		jobVideo_ = videoId;
		jobDir_ = stateDir;
		uint64_t gen = ++jobGen_;
		cancelGen_.store(gen);
		hasJob_ = true;
		status_.store(Fetching);
		error_.clear();
		lk.unlock();
		cv_.notify_all();
	}
}

int SponsorBlockService::fetchNetwork(const std::string& videoId, uint64_t gen, std::string& err, std::vector<SbSegment>& out)
{
	std::string prefix = hashPrefix(videoId, 8);
	std::string url = "https://sponsor.ajay.app/api/skipSegments/" + prefix + "?" + SB_QUERY;
	CURL* c = curl_easy_init();
	if (!c) { err = "curl init failed"; return -1; }
	CurlBuf buf;
	XferCtx xc{gen, &cancelGen_};
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, UA);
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
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, curlXferCtx);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &xc);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curlWrite);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &buf);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	if (cancelGen_.load() != gen)
	{
		err = "cancelled";
		return -2;
	}
	if (buf.overflow)
	{
		err = "response too large";
		return -1;
	}
	if (rc != CURLE_OK)
	{
		err = std::string("network: ") + curl_easy_strerror(rc);
		return (int)rc;
	}
	if (code == 404)
	{
		out.clear();
		return 200;
	}
	if (code != 200)
	{
		err = "HTTP " + std::to_string(code);
		return (int)code;
	}
	std::string perr;
	if (!parseResponse(buf.data, videoId, out, perr))
	{
		err = perr;
		return -1;
	}
	return 200;
}

void SponsorBlockService::workerLoop()
{
	for (;;)
	{
		std::string vid, dir;
		uint64_t gen = 0;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || hasJob_; });
			if (stop_) break;
			hasJob_ = false;
			vid = jobVideo_;
			dir = jobDir_;
			gen = jobGen_;
		}
		std::string err;
		std::vector<SbSegment> segs;
		int http = fetchNetwork(vid, gen, err, segs);
		if (cancelGen_.load() != gen) continue; // superseded by a newer request or shutdown
		long long now = (long long)time(nullptr);
		std::string cdir = dir + "/cache/sponsorblock";
		if (!btValidVideoId(vid) || cdir.empty() || dir.empty()) continue;
		std::string cpath = cdir + "/" + vid + ".sbtxt";
		if (http == 200)
		{
			bool empty = segs.empty();
			writeCacheFile(cpath, segs);
			trimCache(cdir, now, cpath);
			btLog("sb: fetched %s: %zu segments -> %s", vid.c_str(), segs.size(), empty ? "none" : "ready");
			publish(gen, empty ? Empty : Ready, std::move(segs), "", false);
		}
		else
		{
			btLog("sb: lookup failed for %s: %s", vid.c_str(), err.c_str());
			publish(gen, Failed, std::vector<SbSegment>{}, err, false);
		}
	}
}

// ======================= SkipEngine =======================

void SkipEngine::rebuild()
{
	ranges_.clear();
	std::vector<SbSegment> f;
	for (const auto& s : raw_)
	{
		if (s.cat < 0 || s.cat >= SB_CAT_COUNT) continue;
		if (!(catMask_ & (1u << s.cat))) continue;
		if (!std::isfinite(s.start) || !std::isfinite(s.end) || s.start < 0 || s.end <= s.start + 0.05) continue;
		f.push_back(s);
	}
	std::sort(f.begin(), f.end(), [](const SbSegment& a, const SbSegment& b) {
		return a.start < b.start || (a.start == b.start && a.end < b.end);
	});
	for (const auto& s : f)
	{
		if (!ranges_.empty() && s.start <= ranges_.back().end + 0.05)
		{
			SbRange& r = ranges_.back();
			r.end = std::max(r.end, s.end);
			r.catMask |= (1u << s.cat);
			if (!s.uuid.empty() && r.uuids.size() < 32) r.uuids.push_back(s.uuid);
		}
		else
		{
			SbRange r;
			r.start = s.start;
			r.end = s.end;
			r.catMask = (1u << s.cat);
			r.firstCat = s.cat;
			if (!s.uuid.empty()) r.uuids.push_back(s.uuid);
			ranges_.push_back(std::move(r));
		}
	}
	lastSkipRange_ = -1;
	skippedCount_ = 0;
}

void SkipEngine::clearVideo(bool enabledForVideo)
{
	raw_.clear();
	ranges_.clear();
	videoEnabled_ = enabledForVideo;
	skippedCount_ = 0;
	lastSkipRange_ = -1;
	lastSkipAtMs_ = 0;
}

void SkipEngine::loadSegments(const std::vector<SbSegment>& segs)
{
	raw_ = segs;
	rebuild();
}

void SkipEngine::setMaster(bool on)
{
	master_ = on;
}

void SkipEngine::setVideoEnabled(bool on)
{
	videoEnabled_ = on;
}

void SkipEngine::setCategoryMask(uint32_t mask)
{
	mask &= (1u << SB_CAT_COUNT) - 1;
	if (mask == catMask_) return;
	catMask_ = mask;
	rebuild();
}

bool SkipEngine::poll(double pos, double dur, bool paused, bool buffering, bool seeking, long long nowMs, SbProposal& out)
{
	if (!active() || paused || buffering || seeking) return false;
	if (ranges_.empty()) return false;
	if (lastSkipAtMs_ > 0 && nowMs - lastSkipAtMs_ < 450) return false; // settle after a seek/skip
	if (!std::isfinite(pos) || pos < 0) return false;
	out = SbProposal{};
	for (int i = 0; i < (int)ranges_.size(); i++)
	{
		SbRange& r = ranges_[i];
		if (r.skipped || r.suppressed) continue;
		if (pos < r.start - 0.15) break; // sorted by start
		if (pos >= r.end - 0.05) continue; // missed / already past
		double target = r.end + 0.02;
		if (dur > 0.5 && target > dur - 0.02) target = std::max(pos + 0.05, dur - 0.02);
		if (target <= pos + 0.05) { r.skipped = true; continue; } // cannot move forward: never loop
		out.range = i;
		out.seekTo = target;
		out.start = r.start;
		out.end = r.end;
		int extra = 0;
		for (int c = 0; c < SB_CAT_COUNT; c++) if (r.catMask & (1u << c)) extra++;
		char b[160];
		if (extra > 1)
			snprintf(b, sizeof b, "Skipped %s (+%d more) - %.1f s", kSbCatNames[r.firstCat], extra - 1, r.end - r.start);
		else
			snprintf(b, sizeof b, "Skipped %s - %.1f s", kSbCatNames[r.firstCat], r.end - r.start);
		out.toast = b;
		return true;
	}
	return false;
}

void SkipEngine::commit(const SbProposal& p, bool seekOk, long long nowMs)
{
	if (p.range < 0 || p.range >= (int)ranges_.size()) return;
	SbRange& r = ranges_[p.range];
	r.skipped = true;
	if (seekOk) skippedCount_++;
	lastSkipRange_ = seekOk ? p.range : -1;
	lastSkipAtMs_ = nowMs;
}

bool SkipEngine::undo(double& outSeek, std::string& outToast)
{
	if (lastSkipRange_ < 0 || lastSkipRange_ >= (int)ranges_.size()) return false;
	SbRange& r = ranges_[lastSkipRange_];
	r.suppressed = true; // user explicitly chose to watch it: do not auto-skip this range again this video
	r.skipped = true;
	outSeek = std::max(0.0, r.start);
	outToast = "Skip undone - replaying segment";
	lastSkipRange_ = -1;
	if (skippedCount_ > 0) skippedCount_--;
	return true;
}

void SkipEngine::onUserSeek(double target, long long nowMs)
{
	for (auto& r : ranges_)
	{
		if (r.suppressed) continue;
		r.skipped = (r.end <= target + 0.05);
	}
	lastSkipRange_ = -1;
	lastSkipAtMs_ = nowMs;
}
