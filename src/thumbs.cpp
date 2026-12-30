// BananaTube Phase 5 - thumbnail downloader/decoder/cache.
#include "thumbs.h"
#include "common.h"
#include "json_min.h"
#include <SDL_image.h>
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <functional>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

constexpr int SMALL_W = 192, SMALL_H = 108;
constexpr int BIG_W = 960, BIG_H = 540;
constexpr int AVATAR_W = 160, AVATAR_H = 160;
constexpr const char* UA = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
constexpr const char* TV_UA =
	"Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";
constexpr const char* TV_CLIENT_VERSION = "7.20260707.07.00";
constexpr size_t MAX_IMG = 3 * 1024 * 1024;
constexpr int THUMB_WORKERS = 3;
constexpr size_t MAX_SMALL_ENTRIES = 96;

bool validChannelKey(const std::string& id)
{
	if (id.size() != 24 || id.compare(0, 2, "UC") != 0) return false;
	for (size_t i = 2; i < id.size(); i++)
	{
		unsigned char c = (unsigned char)id[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

bool hostEndsWith(const std::string& h, const char* suffix)
{
	size_t n = strlen(suffix);
	return h.size() >= n && h.compare(h.size() - n, n, suffix) == 0;
}

std::string normalizeAvatarUrl(std::string u)
{
	if (u.size() > 1500) return "";
	if (u.rfind("//", 0) == 0) u = "https:" + u;
	else if (u.rfind("http://", 0) == 0) u = "https://" + u.substr(7);
	if (u.rfind("https://", 0) != 0) return "";
	for (unsigned char c : u)
		if (c <= 32 || c == 127 || c == '\\' || c == '"' || c == '\'') return "";
	size_t slash = u.find('/', 8);
	if (slash == std::string::npos || slash <= 8) return "";
	std::string host = u.substr(8, slash - 8);
	for (char& c : host) c = (char)tolower((unsigned char)c);
	if (host != "yt3.googleusercontent.com" && host != "yt3.ggpht.com" &&
	    !hostEndsWith(host, ".googleusercontent.com") && !hostEndsWith(host, ".ggpht.com"))
		return "";
	return u;
}

const JsonValue* findKeyRec(const JsonValue& v, const char* key, int depth = 0)
{
	if (depth > 30) return nullptr;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* x = v.get(key)) return x;
		for (const auto& kv : v.obj)
			if (const JsonValue* r = findKeyRec(kv.second, key, depth + 1)) return r;
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
			if (const JsonValue* r = findKeyRec(x, key, depth + 1)) return r;
	}
	return nullptr;
}

bool avatarUrlFromNode(const JsonValue* node, std::string& out)
{
	if (!node || node->type != JsonValue::Object) return false;
	const JsonValue* thumbs = node->get("thumbnails");
	if (!thumbs || thumbs->type != JsonValue::Array || thumbs->arr.empty()) return false;
	std::string best;
	for (const auto& t : thumbs->arr)
		if (const std::string* u = t.getStr("url")) best = *u;
	best = normalizeAvatarUrl(best);
	if (best.empty()) return false;
	out = std::move(best);
	return true;
}

bool findAvatarUrl(const JsonValue& root, std::string& out)
{
	if (const JsonValue* hdr = findKeyRec(root, "channelHeaderRenderer"))
		if (const JsonValue* av = hdr->get("avatar"))
			if (avatarUrlFromNode(av, out)) return true;
	if (const JsonValue* cm = findKeyRec(root, "channelMetadataRenderer"))
		if (const JsonValue* av = cm->get("avatar"))
			if (avatarUrlFromNode(av, out)) return true;
	std::function<bool(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) -> bool {
		if (depth > 24) return false;
		if (v.type == JsonValue::Object)
		{
			for (const auto& kv : v.obj)
			{
				if (kv.first == "avatar" && avatarUrlFromNode(&kv.second, out)) return true;
				if (walk(kv.second, depth + 1)) return true;
			}
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr)
				if (walk(x, depth + 1)) return true;
		}
		return false;
	};
	return walk(root, 0);
}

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

void trimDir(const std::string& dir, long long now)
{
	DIR* d = opendir(dir.c_str());
	if (!d) return;
	struct E { std::string p; long long mt; long long sz; };
	std::vector<E> es;
	long long total = 0;
	dirent* e;
	while ((e = readdir(d)))
	{
		if (e->d_name[0] == '.') continue;
		std::string p = dir + "/" + e->d_name;
		struct stat st{};
		if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
		if (st.st_mtime < now - 30 * 86400) { unlink(p.c_str()); continue; }
		es.push_back({p, (long long)st.st_mtime, (long long)st.st_size});
		total += st.st_size;
	}
	closedir(d);
	std::sort(es.begin(), es.end(), [](const E& a, const E& b) { return a.mt < b.mt; });
	const size_t MAX_FILES = 400;
	const long long MAX_BYTES = 16ll * 1024 * 1024;
	while (es.size() > MAX_FILES || total > MAX_BYTES)
	{
		total -= es.front().sz;
		unlink(es.front().p.c_str());
		es.erase(es.begin());
	}
}

struct WriteCtx
{
	std::string data;
	bool overflow = false;
	Thumbs* owner = nullptr;
	const std::atomic<bool>* cancel = nullptr;
};

size_t writeCb(char* p, size_t s, size_t n, void* ud)
{
	auto* w = (WriteCtx*)ud;
	size_t len = s * n;
	if (w->data.size() + len > MAX_IMG) { w->overflow = true; return 0; }
	w->data.append(p, len);
	return len;
}

int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* w = (WriteCtx*)ud;
	return (w && w->cancel && w->cancel->load()) ? 1 : 0;
}

bool readFile(const std::string& path, std::string& out)
{
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	if (sz <= 0 || sz > (long)MAX_IMG) { fclose(f); return false; }
	fseek(f, 0, SEEK_SET);
	out.resize((size_t)sz);
	size_t got = fread(&out[0], 1, (size_t)sz, f);
	fclose(f);
	if (got != (size_t)sz) { out.clear(); return false; }
	return true;
}

void writeFileAtomic(const std::string& path, const std::string& data)
{
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return;
	fwrite(data.data(), 1, data.size(), f);
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

} // namespace

bool Thumbs::init(const std::string& stateDir)
{
	dir_ = stateDir + "/cache/thumbs";
	mkdirP(dir_);
	if (!(IMG_Init(IMG_INIT_JPG) & IMG_INIT_JPG))
	{
		btLog("thumbs: IMG_Init(JPG) failed: %s", IMG_GetError());
		return false;
	}
	imgInited_ = true;
	for (int i = 0; i < THUMB_WORKERS; i++)
		workers_.emplace_back(&Thumbs::workerLoop, this, i);
	btLog("thumbs: workers=%d started, cache %s", THUMB_WORKERS, dir_.c_str());
	return true;
}

void Thumbs::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
		cancel_.store(true);
	}
	cv_.notify_all();
	for (auto& w : workers_)
		if (w.joinable()) w.join();
	workers_.clear();
	if (imgInited_)
	{
		IMG_Quit();
		imgInited_ = false;
	}
}

void Thumbs::beginFrame()
{
	frameSeq_++;
	frameOrder_ = 0;
	frameActive_ = true;
}

void Thumbs::endFrame()
{
	if (!frameActive_) return;
	frameActive_ = false;
	std::vector<std::string> dropped;
	{
		std::lock_guard<std::mutex> g(m_);
		jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
		                           [&](const Job& j) {
			                           if (j.wantSmall && !j.avatar && j.frame != 0 && j.frame != frameSeq_)
			                           {
				                           dropped.push_back(j.id);
				                           return true;
			                           }
			                           return false;
		                           }),
		            jobs_.end());
	}
	for (const auto& id : dropped) smallPending_.erase(id);
	if (!dropped.empty() && getenv("BT_DEBUG"))
		btLog("thumbs: dropped %zu stale queued thumbs", dropped.size());
}

void Thumbs::enqueue(const std::string& id, bool wantSmall, bool wantBig, uint64_t frame, uint64_t order)
{
	if (!btValidVideoId(id)) return;
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		Job job;
		job.id = id;
		job.wantSmall = wantSmall;
		job.wantBig = wantBig;
		job.smallGen = smallGen_;
		job.frame = frame;
		job.order = order;
		jobs_.push_back(std::move(job));
	}
	cv_.notify_one();
}

std::string Thumbs::smallPath(const std::string& id) const { return dir_ + "/" + id + "_mq.jpg"; }
std::string Thumbs::bigPath(const std::string& id) const { return dir_ + "/" + id + "_big.jpg"; }
std::string Thumbs::avatarPath(const std::string& channelId) const { return dir_ + "/avatar_" + channelId + ".jpg"; }
std::string Thumbs::avatarUrlPath(const std::string& channelId) const { return dir_ + "/avatar_" + channelId + ".url"; }

bool Thumbs::fetchUrl(const std::string& url, std::string& bytes, const char*& err,
                      const std::string& postBody, bool tvJson)
{
	struct CurlHolder
	{
		CURL* h = nullptr;
		~CurlHolder()
		{
			if (h) curl_easy_cleanup(h);
		}
	};
	thread_local CurlHolder holder;
	if (!holder.h) holder.h = curl_easy_init();
	CURL* c = holder.h;
	if (!c) { err = "curl init"; return false; }
	curl_easy_reset(c);
	WriteCtx ctx;
	ctx.owner = this;
	ctx.cancel = &cancel_;
	struct curl_slist* hs = nullptr;
	if (tvJson)
	{
		hs = curl_slist_append(hs, "Content-Type: application/json");
		hs = curl_slist_append(hs, "Accept: application/json");
		hs = curl_slist_append(hs, "Accept-Language: en-US,en;q=0.9");
		hs = curl_slist_append(hs, "X-YouTube-Client-Name: 7");
		hs = curl_slist_append(hs, (std::string("X-YouTube-Client-Version: ") + TV_CLIENT_VERSION).c_str());
		hs = curl_slist_append(hs, "Origin: https://www.youtube.com");
		hs = curl_slist_append(hs, "Referer: https://www.youtube.com/tv");
	}
	else
	{
		hs = curl_slist_append(hs, "Accept: image/jpeg,image/*;q=0.8,*/*;q=0.5");
	}
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, tvJson ? TV_UA : UA);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	if (tvJson)
	{
		curl_easy_setopt(c, CURLOPT_POST, 1L);
		curl_easy_setopt(c, CURLOPT_POSTFIELDS, postBody.data());
		curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)postBody.size());
		curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
		curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
	}
	else
	{
		curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	}
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, tvJson ? 9L : 7L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctx);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_slist_free_all(hs);
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (ctx.overflow) { err = "too large"; return false; }
	if (code != 200) { err = "HTTP error"; return false; }
	if (ctx.data.empty()) { err = "empty"; return false; }
	bytes = std::move(ctx.data);
	return true;
}

bool Thumbs::decodeScaled(const std::string& bytes, int tw, int th, ThumbImage& out)
{
	if (bytes.empty()) return false;
	SDL_RWops* rw = SDL_RWFromConstMem(bytes.data(), (int)bytes.size());
	if (!rw) return false;
	SDL_Surface* src = IMG_Load_RW(rw, 1);
	if (!src) return false;
	SDL_Surface* rgba = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGBA32, 0);
	SDL_FreeSurface(src);
	if (!rgba) return false;
	SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_RGBA32);
	if (!dst) { SDL_FreeSurface(rgba); return false; }
	SDL_SetSurfaceBlendMode(rgba, SDL_BLENDMODE_NONE);
	if (SDL_SoftStretchLinear(rgba, nullptr, dst, nullptr) < 0) SDL_BlitScaled(rgba, nullptr, dst, nullptr);
	out.w = tw;
	out.h = th;
	out.rgba.resize((size_t)tw * th * 4);
	for (int y = 0; y < th; y++)
		memcpy(out.rgba.data() + (size_t)y * tw * 4, (const uint8_t*)dst->pixels + (size_t)y * dst->pitch, (size_t)tw * 4);
	SDL_FreeSurface(dst);
	SDL_FreeSurface(rgba);
	return true;
}

bool Thumbs::loadOrFetch(const std::string& id, bool big, ThumbImage& out, std::string& how)
{
	if (!btValidVideoId(id)) return false;
	long long t0 = btNowMs();
	const int tw = big ? BIG_W : SMALL_W, th = big ? BIG_H : SMALL_H;
	const std::string path = big ? bigPath(id) : smallPath(id);
	std::string bytes;
	if (readFile(path, bytes) && decodeScaled(bytes, tw, th, out))
	{
		how = "disk";
		return true;
	}
	const std::string base = "https://i.ytimg.com/vi/" + id + "/";
	std::string url = base + (big ? "hq720.jpg" : "mqdefault.jpg");
	const char* ferr = "";
	bool fetched = fetchUrl(url, bytes, ferr);
	if (!fetched && big)
	{
		// hq720 is not available for every video: fall back to the 16:9 mqdefault frame
		fetched = fetchUrl(base + "mqdefault.jpg", bytes, ferr);
		how = "net-fallback";
	}
	else if (fetched) how = "net";
	if (!fetched)
	{
		btLog("thumbs: %s %s failed: %s", id.c_str(), big ? "big" : "small", ferr);
		return false;
	}
	if (!decodeScaled(bytes, tw, th, out))
	{
		btLog("thumbs: %s %s decode failed (%zu bytes)", id.c_str(), big ? "big" : "small", bytes.size());
		return false;
	}
	writeFileAtomic(path, bytes);
	btLog("thumbs: %s %s fetched (%zu bytes, %lld ms)", id.c_str(), big ? "big" : "small", bytes.size(), btNowMs() - t0);
	return true;
}

bool Thumbs::loadOrFetchAvatar(const std::string& channelId, const std::string& suppliedUrl, ThumbImage& out, std::string& how)
{
	if (!validChannelKey(channelId)) return false;
	long long t0 = btNowMs();
	const std::string path = avatarPath(channelId);
	const std::string urlPath = avatarUrlPath(channelId);
	std::string bytes;
	if (readFile(path, bytes) && decodeScaled(bytes, AVATAR_W, AVATAR_H, out))
	{
		how = "disk";
		return true;
	}
	std::string url = normalizeAvatarUrl(suppliedUrl);
	if (url.empty())
	{
		std::string cached;
		if (readFile(urlPath, cached))
		{
			while (!cached.empty() && (cached.back() == '\n' || cached.back() == '\r' || cached.back() == ' ')) cached.pop_back();
			url = normalizeAvatarUrl(cached);
		}
	}
	auto resolveUrl = [&]() -> bool {
		std::string meta;
		const char* merr = "";
		std::string body = std::string("{\"context\":{\"client\":{\"hl\":\"en\",\"gl\":\"US\",\"clientName\":\"TVHTML5\",\"clientVersion\":\"") +
		                   TV_CLIENT_VERSION + "\"}},\"browseId\":\"" + channelId + "\"}";
		if (!fetchUrl("https://www.youtube.com/youtubei/v1/browse?prettyPrint=false", meta, merr, body, true))
		{
			btLog("thumbs: avatar lookup %s failed: %s", channelId.c_str(), merr);
			return false;
		}
		JsonValue root;
		std::string perr;
		if (!btParseJson(meta, root, perr))
		{
			btLog("thumbs: avatar lookup %s invalid JSON", channelId.c_str());
			return false;
		}
		std::string found;
		if (!findAvatarUrl(root, found))
		{
			btLog("thumbs: avatar lookup %s returned no avatar URL", channelId.c_str());
			return false;
		}
		url = std::move(found);
		writeFileAtomic(urlPath, url + "\n");
		return true;
	};
	bool resolved = false;
	if (url.empty())
	{
		if (!resolveUrl()) return false;
		resolved = true;
	}
	const char* ferr = "";
	bool fetched = fetchUrl(url, bytes, ferr);
	if (!fetched && !resolved && resolveUrl())
	{
		// A cached/account avatar URL may have expired; refresh the channel metadata once.
		fetched = fetchUrl(url, bytes, ferr);
	}
	if (!fetched)
	{
		btLog("thumbs: avatar %s download failed: %s", channelId.c_str(), ferr);
		return false;
	}
	if (!decodeScaled(bytes, AVATAR_W, AVATAR_H, out))
	{
		btLog("thumbs: avatar %s decode failed (%zu bytes)", channelId.c_str(), bytes.size());
		return false;
	}
	writeFileAtomic(path, bytes);
	btLog("thumbs: avatar %s fetched (%zu bytes, %lld ms)", channelId.c_str(), bytes.size(), btNowMs() - t0);
	how = "net";
	return true;
}

void Thumbs::workerLoop(int index)
{
#ifdef __linux__
	pid_t tid = (pid_t)syscall(SYS_gettid);
	setpriority(PRIO_PROCESS, tid, 12);
#endif
	if (index == 0) trimDir(dir_, (long long)time(nullptr));
	long long now = (long long)time(nullptr);
	int done = 0;
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || !jobs_.empty(); });
			if (stop_) break;
			auto rank = [](const Job& j) {
				if (j.wantSmall && !j.avatar) return 0;
				if (j.avatar) return 1;
				return 2;
			};
			auto best = jobs_.begin();
			for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
			{
				int r = rank(*it), br = rank(*best);
				if (r < br || (r == br && it->order < best->order)) best = it;
			}
			job = *best;
			jobs_.erase(best);
		}
		if (cancel_.load()) break;
		Result r;
		r.id = job.id;
		r.avatar = job.avatar;
		r.smallGen = job.smallGen;
		if (job.avatar)
		{
			std::string how;
			r.smallTried = true;
			r.smallOk = loadOrFetchAvatar(job.id.substr(3), job.url, r.small, how);
		}
		else
		{
			if (job.wantSmall)
			{
				std::string how;
				r.smallTried = true;
				r.smallOk = loadOrFetch(job.id, false, r.small, how);
			}
			if (job.wantBig)
			{
				std::string how;
				r.bigTried = true;
				r.bigOk = loadOrFetch(job.id, true, r.big, how);
			}
		}
		{
			std::lock_guard<std::mutex> g(m_);
			if (!stop_) results_.push_back(std::move(r));
		}
		if (index == 0 && ++done % 50 == 0)
		{
			now = (long long)time(nullptr);
			trimDir(dir_, now);
		}
	}
}

void Thumbs::ensureSmall(const std::string& videoId)
{
	if (!btValidVideoId(videoId) || workers_.empty()) return;
	auto it = entries_.find(videoId);
	if (it != entries_.end() && it->second.small.ok()) return;
	if (smallFailed_.count(videoId)) return;
	if (smallPending_.count(videoId))
	{
		if (frameActive_)
		{
			uint64_t order = ++frameOrder_;
			std::lock_guard<std::mutex> g(m_);
			for (auto& j : jobs_)
				if (j.id == videoId && j.wantSmall && !j.avatar)
				{
					if (j.frame != frameSeq_ || order < j.order)
					{
						j.frame = frameSeq_;
						j.order = order;
						cv_.notify_one();
					}
					break;
				}
		}
		return;
	}
	smallPending_.insert(videoId);
	if (frameActive_) enqueue(videoId, true, false, frameSeq_, ++frameOrder_);
	else enqueue(videoId, true, false, 0, ~0ull);
}

void Thumbs::ensureBig(const std::string& videoId)
{
	if (!btValidVideoId(videoId) || workers_.empty()) return;
	auto it = entries_.find(videoId);
	if (it != entries_.end() && it->second.big.ok()) return;
	if (bigFailed_.count(videoId) || bigPending_.count(videoId)) return;
	// Only the currently selected video needs its large artwork. Drop older queued big jobs
	// (for example rows scrolled past) so they never waste bandwidth or delay the current one.
	std::vector<std::string> droppedBig;
	{
		std::lock_guard<std::mutex> g(m_);
		for (auto jt = jobs_.begin(); jt != jobs_.end();)
		{
			if (jt->wantBig && !jt->wantSmall && !jt->avatar && jt->id != videoId)
			{
				droppedBig.push_back(jt->id);
				jt = jobs_.erase(jt);
			}
			else ++jt;
		}
	}
	for (const auto& id : droppedBig) bigPending_.erase(id);
	// Queue the small thumbnail immediately, then the large one as a lower-priority job so a
	// 200 KB+ detail image never delays the small thumbnails visible in lists.
	ensureSmall(videoId);
	bigPending_.insert(videoId);
	enqueue(videoId, false, true, 0, ~0ull);
}

void Thumbs::ensureAvatar(const std::string& channelId, const std::string& url)
{
	if (!validChannelKey(channelId) || workers_.empty()) return;
	const std::string key = "av:" + channelId;
	auto it = entries_.find(key);
	if (it != entries_.end() && it->second.small.ok()) return;
	if (smallFailed_.count(key) || smallPending_.count(key)) return;
	smallPending_.insert(key);
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		Job job;
		job.id = key;
		job.wantSmall = true;
		job.avatar = true;
		job.url = normalizeAvatarUrl(url);
		job.frame = 0;
		job.order = 0;
		jobs_.push_back(std::move(job));
	}
	cv_.notify_one();
}

SDL_Texture* Thumbs::avatarTexture(const std::string& channelId, SDL_Renderer* ren)
{
	if (!validChannelKey(channelId)) return nullptr;
	return smallTexture("av:" + channelId, ren);
}

void Thumbs::poll(SDL_Renderer* ren)
{
	std::vector<Result> rs;
	{
		std::lock_guard<std::mutex> g(m_);
		rs.swap(results_);
	}
	bool changed = false;
	for (auto& r : rs)
	{
		if (r.smallTried)
		{
			bool staleSmall = !r.avatar && r.smallGen != smallGen_;
			if (!staleSmall)
			{
				smallPending_.erase(r.id);
				if (r.smallOk)
				{
					Entry& e = entries_[r.id];
					// an evicted big entry needs bigPending cleared correctly; smallTried stays implicit by .small.ok()
					e.small = std::move(r.small);
					changed = true;
				}
				else smallFailed_.insert(r.id);
			}
		}
		if (r.bigTried)
		{
			bigPending_.erase(r.id);
			if (r.bigOk)
			{
				Entry& e = entries_[r.id];
				e.big = std::move(r.big);
				e.bigStamp = ++bigCounter_;
				changed = true;
			}
			else bigFailed_.insert(r.id);
		}
	}
	if (changed)
	{
		// Keep the small-thumbnail working set bounded while preserving the rows currently on
		// screen (their stamps are refreshed on every draw).
		for (;;)
		{
			size_t count = 0;
			std::string oldest;
			uint64_t oldestStamp = UINT64_MAX;
			for (auto& kv : entries_)
			{
				if (kv.first.size() >= 3 && kv.first.compare(0, 3, "av:") == 0) continue;
				if (!kv.second.small.ok()) continue;
				count++;
				if (kv.second.smallStamp < oldestStamp) { oldestStamp = kv.second.smallStamp; oldest = kv.first; }
			}
			if (count <= MAX_SMALL_ENTRIES || oldest.empty()) break;
			Entry& e = entries_[oldest];
			if (e.smallTex && ren) { SDL_DestroyTexture(e.smallTex); e.smallTex = nullptr; }
			e.small = ThumbImage{};
			e.smallStamp = 0;
		}
		// keep at most 4 large decoded images/textures in RAM at once
		for (;;)
		{
			int count = 0;
			std::string oldest;
			uint64_t oldestStamp = UINT64_MAX;
			for (auto& kv : entries_)
			{
				if (!kv.second.big.ok()) continue;
				count++;
				if (kv.second.bigStamp < oldestStamp) { oldestStamp = kv.second.bigStamp; oldest = kv.first; }
			}
			if (count <= 4 || oldest.empty()) break;
			Entry& e = entries_[oldest];
			if (e.bigTex && ren) { SDL_DestroyTexture(e.bigTex); e.bigTex = nullptr; }
			e.big = ThumbImage{};
		}
		version_++;
	}
}

bool Thumbs::ready(const std::string& videoId) const
{
	auto it = entries_.find(videoId);
	return it != entries_.end() && (it->second.small.ok() || it->second.big.ok());
}

const ThumbImage* Thumbs::smallImage(const std::string& videoId) const
{
	auto it = entries_.find(videoId);
	return it != entries_.end() && it->second.small.ok() ? &it->second.small : nullptr;
}

const ThumbImage* Thumbs::bigImage(const std::string& videoId) const
{
	auto it = entries_.find(videoId);
	return it != entries_.end() && it->second.big.ok() ? &it->second.big : nullptr;
}

SDL_Texture* Thumbs::smallTexture(const std::string& videoId, SDL_Renderer* ren)
{
	if (!ren) return nullptr;
	auto it = entries_.find(videoId);
	if (it == entries_.end() || !it->second.small.ok()) return nullptr;
	Entry& e = it->second;
	e.smallStamp = ++smallCounter_;
	if (!e.smallTex)
	{
		e.smallTex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, e.small.w, e.small.h);
		if (e.smallTex)
		{
			SDL_SetTextureBlendMode(e.smallTex, SDL_BLENDMODE_NONE);
			SDL_SetTextureScaleMode(e.smallTex, SDL_ScaleModeLinear);
			SDL_UpdateTexture(e.smallTex, nullptr, e.small.rgba.data(), e.small.w * 4);
		}
	}
	return e.smallTex;
}

SDL_Texture* Thumbs::bigTexture(const std::string& videoId, SDL_Renderer* ren)
{
	if (!ren) return nullptr;
	auto it = entries_.find(videoId);
	if (it == entries_.end() || !it->second.big.ok()) return nullptr;
	Entry& e = it->second;
	if (!e.bigTex)
	{
		e.bigTex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, e.big.w, e.big.h);
		if (e.bigTex)
		{
			SDL_SetTextureBlendMode(e.bigTex, SDL_BLENDMODE_NONE);
			SDL_SetTextureScaleMode(e.bigTex, SDL_ScaleModeLinear);
			SDL_UpdateTexture(e.bigTex, nullptr, e.big.rgba.data(), e.big.w * 4);
		}
	}
	return e.bigTex;
}

void Thumbs::destroyTextures(SDL_Renderer* ren)
{
	for (auto& kv : entries_)
	{
		if (kv.second.smallTex) { if (ren) SDL_DestroyTexture(kv.second.smallTex); kv.second.smallTex = nullptr; }
		if (kv.second.bigTex) { if (ren) SDL_DestroyTexture(kv.second.bigTex); kv.second.bigTex = nullptr; }
	}
}

void Thumbs::releaseSmall(SDL_Renderer* ren)
{
	{
		std::lock_guard<std::mutex> g(m_);
		smallGen_++;
		jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
		                           [](const Job& j) { return j.wantSmall && !j.avatar; }),
		            jobs_.end());
	}
	int released = 0;
	for (auto& kv : entries_)
	{
		if (kv.first.size() >= 3 && kv.first.compare(0, 3, "av:") == 0) continue;
		if (kv.second.smallTex || kv.second.small.ok()) released++;
		if (kv.second.smallTex)
		{
			if (ren) SDL_DestroyTexture(kv.second.smallTex);
			kv.second.smallTex = nullptr;
		}
		kv.second.small = ThumbImage{};
		kv.second.smallTried = false;
		kv.second.smallStamp = 0;
	}
	smallPending_.clear();
	smallFailed_.clear();
	version_++;
	if (getenv("BT_DEBUG")) btLog("thumbs: released small thumbnails (%d entries)", released);
}
