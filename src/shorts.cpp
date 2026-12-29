// BananaTube 0.9 - Shorts mode background services: feed + prefetch/download + read-only comments.
#include "shorts.h"
#include "auth.h"
#include "common.h"
#include "json_min.h"
#include <curl/curl.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <strings.h>
#include <fcntl.h>
#include <functional>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr const char* UA_WEB = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
constexpr const char* UA_IOS = "com.google.ios.youtube/21.26.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
constexpr const char* UA_IOS_PRODUCER = "com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
constexpr const char* UA_VISIONOS = "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";
constexpr const char* UA_TV = "Mozilla/5.0 (SMART-TV; Linux; Tizen 8.0) AppleWebKit/537.36 (KHTML, like Gecko) SamsungBrowser/7.0 Chrome/108.0.5359.1 TV Safari/537.36";
constexpr const char* WEB_VERSION = "2.20261215.00.00";
constexpr const char* IOS_VERSION = "21.26.4";
constexpr const char* TV_VERSION = "7.20260707.07.00";
constexpr size_t MAX_RESPONSE = 6 * 1024 * 1024;
constexpr size_t MAX_FEED_ITEMS = 200;
constexpr size_t MAX_COMMENTS = 100;
constexpr size_t MAX_COMMENT_CACHE = 6;
constexpr size_t MAX_REPLIES_PER_THREAD = 30;
constexpr size_t MAX_TOTAL_REPLIES = 240;
constexpr long long PREFETCH_BUDGET_BYTES = 72LL * 1024 * 1024;
constexpr size_t MAX_VIDEO_BYTES = 12 * 1024 * 1024;
constexpr size_t MAX_AUDIO_BYTES = 4 * 1024 * 1024;
constexpr double MAX_PREFETCH_DURATION = 120.0; // longer Shorts stream on demand instead of hoarding bandwidth/disk

const char* const IOS_CTX =
	"\"context\":{\"client\":{\"clientName\":\"IOS\",\"clientVersion\":\"21.26.4\",\"deviceMake\":\"Apple\","
	"\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\","
	"\"userAgent\":\"com.google.ios.youtube/21.26.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)\","
	"\"hl\":\"en\",\"gl\":\"US\"}}";
const char* const WEB_CTX =
	"\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"2.20261215.00.00\",\"hl\":\"en\",\"gl\":\"US\"}}";
const char* const TV_CTX =
	"\"context\":{\"client\":{\"clientName\":\"TVHTML5\",\"clientVersion\":\"7.20260707.07.00\",\"hl\":\"en\",\"gl\":\"US\"}}";

std::string jsonEscape(const std::string& s)
{
	std::string o;
	o.reserve(s.size() + 8);
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': o += "\\\""; break;
		case '\\': o += "\\\\"; break;
		case '\n': o += "\\n"; break;
		case '\r': o += "\\r"; break;
		case '\t': o += "\\t"; break;
		default:
			if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
			else o += (char)c;
		}
	}
	return o;
}

struct HttpCancel
{
	const std::atomic<uint64_t>* gen = nullptr;
	uint64_t myGen = 0;
	const std::atomic<bool>* abortFlag = nullptr;
	const ShortsPrefetcher* prefetchOwner = nullptr;
	const std::string* prefetchId = nullptr;
};

bool httpCancelled(const HttpCancel& c)
{
	if (c.gen && c.gen->load() != c.myGen) return true;
	if (c.abortFlag && c.abortFlag->load()) return true;
	if (c.prefetchOwner && c.prefetchId && !c.prefetchOwner->stillWanted(*c.prefetchId)) return true;
	return false;
}

struct HttpSink
{
	std::string data;
	bool overflow = false;
	const HttpCancel* cancel = nullptr;
};

size_t httpWriteCb(char* ptr, size_t size, size_t nmemb, void* ud)
{
	auto* s = (HttpSink*)ud;
	size_t n = size * nmemb;
	if (s->data.size() + n > MAX_RESPONSE) { s->overflow = true; return 0; }
	s->data.append(ptr, n);
	return n;
}

int httpXferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* s = (HttpSink*)ud;
	if (s->cancel && httpCancelled(*s->cancel)) return 1;
	return 0;
}

CURL* threadCurl()
{
	// One persistent easy handle per worker thread: keeps the live HTTP/2 connection and DNS
	// cache warm across Shorts feed/prefetch/comment requests instead of a TLS handshake per call.
	struct Holder
	{
		CURL* h = nullptr;
		~Holder()
		{
			if (h) curl_easy_cleanup(h);
		}
	};
	thread_local Holder holder;
	if (!holder.h) holder.h = curl_easy_init();
	if (holder.h) curl_easy_reset(holder.h);
	return holder.h;
}

bool httpPost(const std::string& url, const std::string& body, const std::vector<std::string>& headers, const std::string& ua,
              std::string& out, std::string& err, const HttpCancel& cancel, long timeoutSec = 12, bool allowRedirects = true,
              long httpVersion = 0)
{
	out.clear();
	err.clear();
	CURL* c = threadCurl();
	if (!c) { err = "curl init failed"; return false; }
	struct curl_slist* sl = nullptr;
	for (const auto& h : headers) sl = curl_slist_append(sl, h.c_str());
	HttpSink sink;
	sink.cancel = &cancel;
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_COOKIEFILE, "");
	curl_easy_setopt(c, CURLOPT_POST, 1L);
	curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.data());
	curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)body.size());
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, sl);
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua.c_str());
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); // gzip/deflate keeps metadata responses small
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	// Authenticated feed requests carry the account Bearer token, so they must never follow redirects.
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, allowRedirects ? 1L : 0L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, timeoutSec);
	if (httpVersion) curl_easy_setopt(c, CURLOPT_HTTP_VERSION, httpVersion);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, httpXferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &sink);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, httpWriteCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	if (sl) curl_slist_free_all(sl);
	if (httpCancelled(cancel)) { err = "cancelled"; return false; }
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (sink.overflow) { err = "response too large"; return false; }
	if (code != 200) { err = "HTTP " + std::to_string(code); return false; }
	out.swap(sink.data);
	return true;
}

bool httpGet(const std::string& url, const std::vector<std::string>& headers, const std::string& ua, std::string& out,
             std::string& err, const HttpCancel& cancel, long timeoutSec = 8)
{
	out.clear();
	err.clear();
	if (url.compare(0, 8, "https://") != 0) { err = "non-https url"; return false; }
	CURL* c = threadCurl();
	if (!c) { err = "curl init failed"; return false; }
	struct curl_slist* sl = nullptr;
	for (const auto& h : headers) sl = curl_slist_append(sl, h.c_str());
	HttpSink sink;
	sink.cancel = &cancel;
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_COOKIEFILE, "");
	curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, sl);
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua.c_str());
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, timeoutSec);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, httpXferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &sink);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, httpWriteCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	if (sl) curl_slist_free_all(sl);
	if (httpCancelled(cancel)) { err = "cancelled"; return false; }
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (sink.overflow) { err = "response too large"; return false; }
	if (code != 200) { err = "HTTP " + std::to_string(code); return false; }
	out.swap(sink.data);
	return true;
}

std::string jtext(const JsonValue* v, int depth = 0)
{
	if (!v || depth > 8) return "";
	if (v->type == JsonValue::String) return v->str;
	if (v->type != JsonValue::Object) return "";
	if (const std::string* s = v->getStr("simpleText")) return *s;
	if (const std::string* s = v->getStr("content")) return *s;
	if (const JsonValue* runs = v->get("runs"); runs && runs->type == JsonValue::Array)
	{
		std::string o;
		for (const auto& r : runs->arr)
			if (const std::string* t = r.getStr("text")) o += *t;
		if (!o.empty()) return o;
	}
	for (const char* k : {"dynamicTextViewModel", "text", "title"})
	{
		if (const JsonValue* x = v->get(k))
		{
			std::string r = jtext(x, depth + 1);
			if (!r.empty()) return r;
		}
	}
	return "";
}

bool validToken(const std::string& t);

std::string b64UrlNoPad(const std::string& in)
{
	static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	std::string out;
	out.reserve((in.size() * 4 + 2) / 3);
	size_t i = 0;
	while (i + 3 <= in.size())
	{
		unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) | (unsigned char)in[i + 2];
		out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63]; out += tbl[v & 63];
		i += 3;
	}
	size_t rem = in.size() - i;
	if (rem == 1)
	{
		unsigned v = (unsigned char)in[i] << 16;
		out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63];
	}
	else if (rem == 2)
	{
		unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
		out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63]; out += tbl[(v >> 6) & 63];
	}
	return out;
}

// Protobuf ReelSequence{ shortId = 1 }: field 1 (string) = video id, base64url-encoded like YouTube clients send.
std::string reelSeedParams(const std::string& videoId)
{
	std::string pb;
	pb.push_back('\x0a');
	pb.push_back((char)videoId.size());
	pb += videoId;
	return b64UrlNoPad(pb);
}

bool parseSequenceRoot(const JsonValue& root, std::vector<ShortFeedItem>& out, std::string& next, bool allowEmpty,
                       std::string& err)
{
	const JsonValue* entries = root.get("entries");
	if (!entries || entries->type != JsonValue::Array) { err = "unexpected reel feed response"; return false; }
	out.clear();
	for (const auto& e : entries->arr)
	{
		const JsonValue* cmd = e.get("command");
		if (!cmd) continue;
		const JsonValue* rw = cmd->get("reelWatchEndpoint");
		if (!rw) continue;
		const std::string* vid = rw->getStr("videoId");
		if (!vid || !btValidVideoId(*vid)) continue;
		bool dup = false;
		for (const auto& x : out) if (x.videoId == *vid) { dup = true; break; }
		if (!dup) out.push_back(ShortFeedItem{*vid, "", ""});
	}
	next.clear();
	if (const std::string* c = root.getStr("continuation"))
	{
		if (validToken(*c)) next = *c;
	}
	if (next.empty())
	{
		if (const JsonValue* ce = root.get("continuationEndpoint"))
		{
			if (const JsonValue* cc = ce->get("continuationCommand"))
			{
				if (const std::string* t = cc->getStr("token"))
					if (validToken(*t)) next = *t;
			}
		}
	}
	if (out.empty() && !allowEmpty) { err = "empty reel feed"; return false; }
	err.clear();
	return true;
}

bool validToken(const std::string& t)
{
	if (t.empty() || t.size() > 4000) return false;
	for (unsigned char c : t)
		if (c < 0x21 || c > 0x7e) return false;
	return true;
}

std::string findFirstToken(const JsonValue& v, int depth = 0)
{
	if (depth > 50) return "";
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* cc = v.get("continuationCommand"))
		{
			if (const std::string* t = cc->getStr("token"))
				if (!t->empty()) return *t;
		}
		for (const auto& kv : v.obj)
		{
			std::string r = findFirstToken(kv.second, depth + 1);
			if (!r.empty()) return r;
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
		{
			std::string r = findFirstToken(x, depth + 1);
			if (!r.empty()) return r;
		}
	}
	return "";
}

bool ensureDir(const std::string& path)
{
	struct stat st;
	if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
	if (mkdir(path.c_str(), 0700) == 0) return true;
	return errno == EEXIST;
}

void removeAllFilesInDir(const std::string& dir)
{
	DIR* d = opendir(dir.c_str());
	if (!d) return;
	while (dirent* e = readdir(d))
	{
		if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0))) continue;
		std::string p = dir + "/" + e->d_name;
		struct stat st;
		if (lstat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) unlink(p.c_str());
	}
	closedir(d);
}

// In-process fast stream resolver for Shorts prefetch (mirrors extract_fast.py's visionOS portrait tier,
// skipping the URL probe because prefetch downloads verify URLs directly). Falls back to the Python
// resolver in the worker if anything here fails, so parsing/format quirks remain covered by the tested path.
bool validPrefetchVisitor(const std::string& v)
{
	if (v.size() < 20 || v.size() > 2000) return false;
	for (unsigned char c : v)
		if (c < 0x21 || c > 0x7e || c == '\\' || c == '"') return false;
	return true;
}

bool readCachedPrefetchVisitor(const std::string& stateDir, std::string& visitor)
{
	std::string path = stateDir + "/cache/yt_visitor.json";
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	char buf[4096];
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	JsonValue root;
	std::string perr;
	if (!btParseJson(std::string(buf, n), root, perr)) return false;
	const JsonValue* ts = root.get("ts");
	const std::string* v = root.getStr("visitor");
	if (!ts || ts->type != JsonValue::Number || !v) return false;
	double age = (double)time(nullptr) - ts->num;
	if (age < -300 || age >= 12 * 3600) return false;
	if (!validPrefetchVisitor(*v)) return false;
	visitor = *v;
	return true;
}

bool savePrefetchVisitor(const std::string& stateDir, const std::string& visitor)
{
	std::string cacheDir = stateDir + "/cache";
	if (!ensureDir(stateDir) || !ensureDir(cacheDir)) return false;
	std::string path = cacheDir + "/yt_visitor.json";
	std::string tmp = path + ".cpptmp";
	int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return false;
	std::string data = "{\"ts\": " + std::to_string((long long)time(nullptr)) + ", \"visitor\": \"" + visitor + "\"}";
	size_t off = 0;
	bool ok = true;
	while (off < data.size())
	{
		ssize_t w = write(fd, data.data() + off, data.size() - off);
		if (w <= 0) { ok = false; break; }
		off += (size_t)w;
	}
	close(fd);
	if (!ok)
	{
		unlink(tmp.c_str());
		return false;
	}
	if (rename(tmp.c_str(), path.c_str()) != 0)
	{
		unlink(tmp.c_str());
		return false;
	}
	return true;
}

std::mutex gPrefetchVisitorM;

bool loadPrefetchVisitor(const std::string& stateDir, const std::string& videoId, const HttpCancel& cancel,
                         std::string& visitor, std::string& err)
{
	std::lock_guard<std::mutex> vg(gPrefetchVisitorM);
	if (readCachedPrefetchVisitor(stateDir, visitor)) return true;
	std::vector<std::string> headers = {"Accept-Language: en-US,en;q=0.9"};
	std::string html;
	if (!httpGet("https://www.youtube.com/watch?v=" + videoId, headers, UA_WEB, html, err, cancel, 8)) return false;
	size_t p = html.find("\"visitorData\"");
	if (p == std::string::npos) { err = "no visitorData"; return false; }
	p = html.find(':', p + 13);
	if (p == std::string::npos) { err = "bad visitorData"; return false; }
	p++;
	while (p < html.size() && (html[p] == ' ' || html[p] == '\t' || html[p] == '\r' || html[p] == '\n')) p++;
	if (p >= html.size() || html[p] != '"') { err = "bad visitorData"; return false; }
	p++;
	size_t e = p;
	while (e < html.size() && html[e] != '"')
	{
		if (html[e] == '\\') { err = "bad visitorData"; return false; }
		e++;
	}
	if (e >= html.size()) { err = "bad visitorData"; return false; }
	visitor = html.substr(p, e - p);
	if (!validPrefetchVisitor(visitor)) { err = "bad visitorData"; return false; }
	savePrefetchVisitor(stateDir, visitor);
	err.clear();
	return true;
}

struct FastVfmt
{
	double area = 0, h = 0, fps = 0, br = 0;
	int vert = 0;
	std::string url;
};

struct FastAfmt
{
	int def = 0, orig = 0;
	double br = 0, sr = 0;
	std::string url;
};

bool fastHttpsField(const JsonValue* v, std::string& out)
{
	if (!v || v->type != JsonValue::String) return false;
	const std::string& u = v->str;
	if (u.compare(0, 8, "https://") != 0 || u.size() > 4000) return false;
	if (u.find('\n') != std::string::npos || u.find('\r') != std::string::npos) return false;
	out = u;
	return true;
}

bool parseFastPortrait(const JsonValue& root, const std::string& videoId, int quality, ResolvedMedia& m, std::string& err)
{
	if (root.type != JsonValue::Object) { err = "player response not object"; return false; }
	const JsonValue* ps = root.get("playabilityStatus");
	const std::string* status = ps ? ps->getStr("status") : nullptr;
	if (!status || *status != "OK") { err = "playability not OK"; return false; }
	const JsonValue* vd = root.get("videoDetails");
	if (!vd || vd->type != JsonValue::Object)
	{
		err = "no videoDetails";
		return false;
	}
	const std::string* vid = vd->getStr("videoId");
	if (!vid || *vid != videoId) { err = "video id mismatch"; return false; }
	bool liveNow = false;
	if (const JsonValue* mf = root.get("microformat"))
	{
		if (const JsonValue* pm = mf->get("playerMicroformatRenderer"))
		{
			if (const JsonValue* lb = pm->get("liveBroadcastDetails"))
				liveNow = lb->getBool("isLiveNow", false);
		}
	}
	if (vd->getBool("isLive", false) || vd->getBool("isUpcoming", false) || liveNow)
	{
		err = "live";
		return false;
	}
	const JsonValue* sd = root.get("streamingData");
	if (!sd || sd->type != JsonValue::Object) { err = "no streamingData"; return false; }
	const JsonValue* adaptive = sd->get("adaptiveFormats");
	if (!adaptive || adaptive->type != JsonValue::Array || adaptive->arr.empty()) { err = "no adaptive formats"; return false; }
	std::vector<FastVfmt> vs;
	std::vector<FastAfmt> as;
	for (const auto& fv : adaptive->arr)
	{
		if (fv.type != JsonValue::Object) continue;
		const JsonValue* mt = fv.get("mimeType");
		if (!mt || mt->type != JsonValue::String) continue;
		std::string url;
		if (!fastHttpsField(fv.get("url"), url)) continue;
		const JsonValue* sc = fv.get("signatureCipher");
		const JsonValue* ci = fv.get("cipher");
		if ((sc && sc->type != JsonValue::Null) || (ci && ci->type != JsonValue::Null)) continue;
		if (mt->str.compare(0, 9, "video/mp4") == 0 && mt->str.find("avc1") != std::string::npos)
		{
			double h = fv.getNum("height", 0), w = fv.getNum("width", 0);
			if (h <= 0 || w <= 0) continue;
			double fps = fv.getNum("fps", 0);
			double br = fv.getNum("bitrate", 0);
			if (br <= 0) br = fv.getNum("averageBitrate", 0);
			FastVfmt c;
			c.area = w * h;
			c.h = h;
			c.vert = h >= w ? 1 : 0;
			c.fps = fps;
			c.br = br;
			c.url = url;
			vs.push_back(std::move(c));
		}
		else if (mt->str.compare(0, 9, "audio/mp4") == 0 && mt->str.find("mp4a") != std::string::npos)
		{
			FastAfmt c;
			const JsonValue* at = fv.get("audioTrack");
			c.def = (at && at->type == JsonValue::Object && at->getBool("audioIsDefault", false)) ? 1 : 0;
			c.orig = url.find("acont=dubbed") == std::string::npos ? 1 : 0;
			c.br = fv.getNum("bitrate", 0);
			if (c.br <= 0) c.br = fv.getNum("averageBitrate", 0);
			c.sr = fv.getNum("sampleRate", 0);
			c.url = url;
			as.push_back(std::move(c));
		}
	}
	if (vs.empty() || as.empty()) { err = "no avc1/mp4a format"; return false; }
	auto vless = [](const FastVfmt& a, const FastVfmt& b) {
		if (a.area != b.area) return a.area < b.area;
		if (a.fps != b.fps) return a.fps < b.fps;
		return a.br < b.br;
	};
	double budget = quality >= 480 ? 450000.0 : 330000.0;
	double maxH = quality >= 480 ? 854.0 : 640.0;
	std::vector<FastVfmt> within, vertWithin;
	for (const auto& c : vs)
	{
		if (c.area <= budget && c.h <= maxH)
		{
			within.push_back(c);
			if (c.vert) vertWithin.push_back(c);
		}
	}
	FastVfmt vpick;
	if (!within.empty())
	{
		std::vector<FastVfmt>& pool = vertWithin.empty() ? within : vertWithin;
		std::sort(pool.begin(), pool.end(), [&](const FastVfmt& a, const FastVfmt& b) { return vless(b, a); });
		vpick = pool[0];
	}
	else
	{
		std::vector<FastVfmt> vertAll;
		for (const auto& c : vs) if (c.vert) vertAll.push_back(c);
		std::vector<FastVfmt>& pool = vertAll.empty() ? vs : vertAll;
		std::sort(pool.begin(), pool.end(), vless);
		vpick = pool[0];
	}
	std::sort(as.begin(), as.end(), [](const FastAfmt& a, const FastAfmt& b) {
		if (a.def != b.def) return a.def > b.def;
		if (a.orig != b.orig) return a.orig > b.orig;
		if (a.br != b.br) return a.br > b.br;
		return a.sr > b.sr;
	});
	m = ResolvedMedia{};
	m.videoId = videoId;
	m.canonicalUrl = "https://www.youtube.com/watch?v=" + videoId;
	if (const std::string* t = vd->getStr("title")) m.title = *t;
	if (const std::string* a = vd->getStr("author")) m.uploader = *a;
	if (m.uploader.empty())
		if (const std::string* o = vd->getStr("ownerChannelName")) m.uploader = *o;
	if (const JsonValue* ls = vd->get("lengthSeconds"))
	{
		if (ls->type == JsonValue::Number) m.duration = ls->num;
		else if (ls->type == JsonValue::String) m.duration = atof(ls->str.c_str());
	}
	m.videoUrl = vpick.url;
	m.audioUrl = as[0].url;
	m.live = false;
	if (m.videoUrl.compare(0, 8, "https://") != 0 || m.audioUrl.compare(0, 8, "https://") != 0)
	{
		err = "non-https stream";
		return false;
	}
	err.clear();
	return true;
}

bool resolvePrefetchFast(const std::string& stateDir, const std::string& videoId, int quality, const HttpCancel& cancel,
                         ResolvedMedia& m, std::string& err)
{
	std::string visitor;
	if (!loadPrefetchVisitor(stateDir, videoId, cancel, visitor, err)) return false;
	auto fetchPlayer = [&](bool iosProducer, JsonValue& root, std::string& e) -> bool {
		std::string body;
		std::vector<std::string> headers = {
			"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
			"Referer: https://www.youtube.com/", "Accept-Language: en-US,en;q=0.9", "X-Goog-Visitor-Id: " + visitor};
		const char* ua = UA_VISIONOS;
		if (iosProducer)
		{
			// Made-for-kids Shorts report UNPLAYABLE on visionOS; the anonymous iOS producer client returns
			// the same avc1 + mp4a adaptive formats for them.
			body = std::string("{\"context\":{\"client\":{\"clientName\":\"IOS_PRODUCER\",\"clientVersion\":\"0.147.945\",") +
			       "\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\"," +
			       "\"hl\":\"en\",\"gl\":\"US\",\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0}}," +
			       "\"videoId\":\"" + videoId +
			       "\",\"contentCheckOk\":true,\"racyCheckOk\":true,\"playbackContext\":{\"contentPlaybackContext\":{\"html5Preference\":\"HTML5_PREF_WANTS\"}}}";
			headers.push_back("X-YouTube-Client-Name: 92");
			headers.push_back("X-YouTube-Client-Version: 0.147.945");
			ua = UA_IOS_PRODUCER;
		}
		else
		{
			body = std::string("{\"context\":{\"client\":{\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",") +
			       "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\",\"userAgent\":\"" + UA_VISIONOS +
			       "\",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\",\"hl\":\"en\",\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0}}," +
			       "\"videoId\":\"" + videoId +
			       "\",\"contentCheckOk\":true,\"racyCheckOk\":true,\"playbackContext\":{\"contentPlaybackContext\":{\"html5Preference\":\"HTML5_PREF_WANTS\"}}}";
			headers.push_back("X-YouTube-Client-Name: 101");
			headers.push_back("X-YouTube-Client-Version: 1.02");
		}
		std::string resp;
		if (!httpPost("https://www.youtube.com/youtubei/v1/player?prettyPrint=false", body, headers, ua, resp, e,
		              cancel, 10))
			return false;
		std::string perr;
		if (!btParseJson(resp, root, perr)) { e = "invalid JSON: " + perr; return false; }
		return true;
	};
	JsonValue root;
	if (!fetchPlayer(false, root, err)) return false;
	if (parseFastPortrait(root, videoId, quality, m, err)) return true;
	if (err == "playability not OK")
	{
		JsonValue alt;
		std::string altErr;
		ResolvedMedia altMedia;
		std::string altParseErr;
		if (fetchPlayer(true, alt, altErr) && parseFastPortrait(alt, videoId, quality, altMedia, altParseErr))
		{
			m = std::move(altMedia);
			err.clear();
			return true;
		}
		err = "playability not OK";
	}
	return false;
}

} // namespace

// =====================================================================================================
// ShortsFeed
// =====================================================================================================

void ShortsFeed::wake()
{
	cv_.notify_all();
}

void ShortsFeed::start(const std::string& seedVideoId, bool includeSeedItem)
{
	stop();
	{
		std::lock_guard<std::mutex> g(m_);
		items_.clear();
		seen_.clear();
		loading_ = false;
		failed_ = false;
		ended_ = false;
		error_.clear();
		wantMore_ = false;
		retryRequested_ = false;
		stop_ = false;
		seed_ = btValidVideoId(seedVideoId) ? seedVideoId : std::string();
		includeSeedItem_ = includeSeedItem;
		usingSearch_ = false;
		usingTv_ = false;
		personal_ = false;
		continuation_.clear();
		failedAt_ = 0;
		version_++;
		gen_.fetch_add(1);
	}
	thread_ = std::thread([this] { worker(); });
}

void ShortsFeed::stop()
{
	{
		std::lock_guard<std::mutex> g(m_);
		stop_ = true;
		gen_.fetch_add(1);
	}
	cv_.notify_all();
	if (thread_.joinable()) thread_.join();
	std::lock_guard<std::mutex> g(m_);
	loading_ = false;
	wantMore_ = false;
}

void ShortsFeed::requestMore()
{
	std::lock_guard<std::mutex> g(m_);
	if (stop_ || ended_ || loading_) return;
	if (!failed_) wantMore_ = true;
	cv_.notify_all();
}

void ShortsFeed::retry()
{
	std::lock_guard<std::mutex> g(m_);
	if (stop_) return;
	failed_ = false;
	error_.clear();
	wantMore_ = true;
	retryRequested_ = true;
	version_++;
	cv_.notify_all();
}

ShortFeedSnapshot ShortsFeed::snapshot() const
{
	std::lock_guard<std::mutex> g(m_);
	ShortFeedSnapshot s;
	s.items = items_;
	s.loading = loading_;
	s.failed = failed_;
	s.ended = ended_;
	s.error = error_;
	s.version = version_;
	return s;
}

bool ShortsFeed::fetchSequence(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next,
                               std::string& err, uint64_t gen)
{
	std::string body = std::string("{") + IOS_CTX;
	if (!continuation.empty()) body += ",\"continuation\":\"" + jsonEscape(continuation) + "\"}";
	else body += ",\"videoId\":\"" + jsonEscape(seed_) + "\"}";
	std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 5", std::string("X-YouTube-Client-Version: ") + IOS_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	HttpCancel cancel{&gen_, gen};
	std::string resp;
	if (!httpPost("https://www.youtube.com/youtubei/v1/reel/reel_watch_sequence?prettyPrint=false", body, headers, UA_IOS, resp,
	              err, cancel, 12))
		return false;
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr)) { err = "invalid JSON: " + perr; return false; }
	const JsonValue* entries = root.get("entries");
	if (!entries || entries->type != JsonValue::Array) { err = "unexpected reel feed response"; return false; }
	out.clear();
	for (const auto& e : entries->arr)
	{
		const JsonValue* cmd = e.get("command");
		if (!cmd) continue;
		const JsonValue* rw = cmd->get("reelWatchEndpoint");
		if (!rw) continue;
		const std::string* vid = rw->getStr("videoId");
		if (!vid || !btValidVideoId(*vid)) continue;
		bool dup = false;
		for (const auto& x : out) if (x.videoId == *vid) { dup = true; break; }
		if (!dup) out.push_back(ShortFeedItem{*vid, "", ""});
	}
	if (const std::string* c = root.getStr("continuation")) next = validToken(*c) ? *c : "";
	else next.clear();
	// Entries can legitimately be empty on a terminal page; treat empty initial as an error.
	if (out.empty() && continuation.empty()) { err = "empty reel feed"; return false; }
	err.clear();
	return true;
}

bool ShortsFeed::fetchSearch(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next,
                             std::string& err, uint64_t gen)
{
	std::string body = std::string("{") + WEB_CTX + ",\"query\":\"#shorts\"";
	if (!continuation.empty()) body += ",\"continuation\":\"" + jsonEscape(continuation) + "\"";
	body += "}";
	std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 1", std::string("X-YouTube-Client-Version: ") + WEB_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	HttpCancel cancel{&gen_, gen};
	std::string resp;
	if (!httpPost("https://www.youtube.com/youtubei/v1/search?prettyPrint=false", body, headers, UA_WEB, resp, err, cancel, 12))
		return false;
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr)) { err = "invalid JSON: " + perr; return false; }
	out.clear();
	std::set<std::string> seenLocal;
	std::function<void(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) {
		if (depth > 45) return;
		if (v.type == JsonValue::Object)
		{
			if (const JsonValue* sl = v.get("shortsLockupViewModel"))
			{
				std::string id;
				if (const JsonValue* tap = sl->get("onTap"))
				{
					if (const JsonValue* ic = tap->get("innertubeCommand"))
					{
						if (const JsonValue* rw = ic->get("reelWatchEndpoint"))
						{
							if (const std::string* x = rw->getStr("videoId")) id = *x;
						}
						if (id.empty())
						{
							if (const JsonValue* cm = ic->get("commandMetadata"))
								if (const JsonValue* wm = cm->get("webCommandMetadata"))
									if (const std::string* u = wm->getStr("url"))
									{
										size_t p = u->rfind("/shorts/");
										if (p != std::string::npos) id = u->substr(p + 8, 11);
									}
						}
					}
				}
				if (id.empty())
				{
					if (const std::string* ent = sl->getStr("entityId"))
					{
						static const std::string prefix = "shorts-shelf-item-";
						if (ent->compare(0, prefix.size(), prefix) == 0) id = ent->substr(prefix.size());
					}
				}
				if (btValidVideoId(id) && seenLocal.insert(id).second)
				{
					ShortFeedItem it;
					it.videoId = id;
					if (const JsonValue* om = sl->get("overlayMetadata")) it.title = jtext(om->get("primaryText"));
					if (it.title.empty()) it.title = jtext(sl->get("accessibilityText"));
					btTrim(it.title);
					if (it.title.size() > 200) it.title.resize(200);
					out.push_back(std::move(it));
				}
				return;
			}
			for (const auto& kv : v.obj) walk(kv.second, depth + 1);
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr) walk(x, depth + 1);
		}
	};
	walk(root, 0);
	next = findFirstToken(root);
	if (!validToken(next)) next.clear();
	if (out.empty() && continuation.empty()) { err = "empty search fallback"; return false; }
	err.clear();
	return true;
}

bool ShortsFeed::fetchItemWatch(const std::string& bearer, std::string& firstId, std::string& sequenceContinuation,
                                std::string& err, uint64_t gen)
{
	firstId.clear();
	sequenceContinuation.clear();
	const bool personal = !bearer.empty();
	const std::string host = personal ? "https://youtubei.googleapis.com" : "https://www.youtube.com";
	std::string body = std::string("{") + TV_CTX +
	                   ",\"params\":\"CA8%3D\",\"disablePlayerResponse\":true,\"inputType\":\"REEL_WATCH_INPUT_TYPE_SEEDLESS\"}";
	std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 7", std::string("X-YouTube-Client-Version: ") + TV_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	if (personal) headers.push_back("Authorization: Bearer " + bearer);
	HttpCancel cancel{&gen_, gen};
	std::string resp;
	if (!httpPost(host + "/youtubei/v1/reel/reel_item_watch?prettyPrint=false", body, headers, UA_TV, resp, err, cancel, 12,
	              !personal))
		return false;
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr)) { err = "invalid JSON: " + perr; return false; }
	if (const JsonValue* re = root.get("replacementEndpoint"))
	{
		if (const JsonValue* rw = re->get("reelWatchEndpoint"))
		{
			if (const std::string* v = rw->getStr("videoId"))
				if (btValidVideoId(*v)) firstId = *v;
		}
	}
	if (const std::string* sc = root.getStr("sequenceContinuation"))
		if (validToken(*sc)) sequenceContinuation = *sc;
	if (sequenceContinuation.empty()) { err = "no Shorts sequence token"; return false; }
	err.clear();
	return true;
}

bool ShortsFeed::fetchTvSequence(const std::string& bodyExtra, const std::string& bearer, std::vector<ShortFeedItem>& out,
                                 std::string& next, std::string& err, uint64_t gen)
{
	const bool personal = !bearer.empty();
	const std::string host = personal ? "https://youtubei.googleapis.com" : "https://www.youtube.com";
	std::string body = std::string("{") + TV_CTX + bodyExtra + "}";
	std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 7", std::string("X-YouTube-Client-Version: ") + TV_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	if (personal) headers.push_back("Authorization: Bearer " + bearer);
	HttpCancel cancel{&gen_, gen};
	std::string resp;
	if (!httpPost(host + "/youtubei/v1/reel/reel_watch_sequence?prettyPrint=false", body, headers, UA_TV, resp, err, cancel,
	              12, !personal))
		return false;
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr)) { err = "invalid JSON: " + perr; return false; }
	return parseSequenceRoot(root, out, next, true, err);
}

bool ShortsFeed::fetchTvInitial(bool personal, std::vector<ShortFeedItem>& out, std::string& next, std::string& err,
                                uint64_t gen, const std::function<void(const std::string&)>& onFirst)
{
	std::string bearer;
	if (personal)
	{
		if (!auth_) { err = "sign-in unavailable"; return false; }
		bearer = auth_->accessToken();
		if (bearer.empty()) { err = "sign-in token unavailable"; return false; }
	}
	out.clear();
	next.clear();
	if (!seed_.empty())
	{
		std::string extra = ",\"sequenceParams\":\"" + jsonEscape(reelSeedParams(seed_)) + "\"";
		bool ok = fetchTvSequence(extra, bearer, out, next, err, gen);
		if (ok && out.empty())
		{
			err = "empty seeded feed";
			return false;
		}
		return ok;
	}
	std::string firstId, seq;
	if (!fetchItemWatch(bearer, firstId, seq, err, gen)) return false;
	// Start the first Short immediately while the full sequence page is still loading.
	if (onFirst && btValidVideoId(firstId)) onFirst(firstId);
	std::vector<ShortFeedItem> got;
	std::string more;
	if (!fetchTvSequence(",\"sequenceParams\":\"" + jsonEscape(seq) + "\"", bearer, got, more, err, gen)) return false;
	if (btValidVideoId(firstId))
	{
		bool present = false;
		for (const auto& it : got) if (it.videoId == firstId) { present = true; break; }
		if (!present) out.push_back(ShortFeedItem{firstId, "", ""});
	}
	out.insert(out.end(), got.begin(), got.end());
	next = more;
	err.clear();
	return true;
}

bool ShortsFeed::fetchTvMore(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next,
                             std::string& err, uint64_t gen)
{
	std::string bearer;
	if (personal_)
	{
		if (!auth_) { err = "sign-in unavailable"; return false; }
		bearer = auth_->accessToken();
		if (bearer.empty()) { err = "sign-in token unavailable"; return false; }
	}
	return fetchTvSequence(",\"continuation\":\"" + jsonEscape(continuation) + "\"", bearer, out, next, err, gen);
}

void ShortsFeed::worker()
{
	bool needInitial = true;
	uint64_t gen = gen_.load();
	for (;;)
	{
		bool doInitial = false, doMore = false;
		std::string cont;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] {
				if (stop_) return true;
				if (needInitial) return retryRequested_ || !failed_;
				return wantMore_ && !loading_ && !failed_ && !ended_ && !continuation_.empty();
			});
			if (stop_) break;
			if (needInitial && (retryRequested_ || !failed_))
			{
				doInitial = true;
				needInitial = false;
				retryRequested_ = false;
				loading_ = true;
				failed_ = false;
				error_.clear();
				version_++;
				gen = gen_.load();
			}
			else if (!needInitial && wantMore_ && !loading_ && !failed_ && !ended_ && !continuation_.empty())
			{
				doMore = true;
				wantMore_ = false;
				retryRequested_ = false;
				loading_ = true;
				version_++;
				cont = continuation_;
				gen = gen_.load();
			}
			else if (!needInitial && wantMore_ && continuation_.empty())
			{
				ended_ = true;
				wantMore_ = false;
				version_++;
				continue;
			}
			else continue;
		}
		long long t0 = btNowMs();
		std::vector<ShortFeedItem> got;
		std::string next, err;
		bool ok = false;
		bool earlyFirstPublished = false;
		auto publishFirst = [&](const std::string& vid) {
			if (earlyFirstPublished || !btValidVideoId(vid)) return;
			std::lock_guard<std::mutex> g(m_);
			if (stop_ || gen_.load() != gen) return;
			if (seen_.insert(vid).second && items_.size() < MAX_FEED_ITEMS)
			{
				items_.push_back(ShortFeedItem{vid, "", ""});
				earlyFirstPublished = true;
				version_++;
			}
		};
		if (doInitial)
		{
			bool personal = auth_ && auth_->signedIn();
			std::string tvErr;
			if (personal)
			{
				if (fetchTvInitial(true, got, next, err, gen, publishFirst))
				{
					ok = true;
					usingTv_ = true;
					personal_ = true;
					usingSearch_ = false;
				}
				else if (gen_.load() == gen)
				{
					btLog("shorts: personalized feed failed (%s); trying anonymous feed", err.c_str());
					got.clear();
					next.clear();
					err.clear();
				}
			}
			if (!ok && gen_.load() == gen)
			{
				if (fetchTvInitial(false, got, next, err, gen, publishFirst))
				{
					ok = true;
					usingTv_ = true;
					personal_ = false;
					usingSearch_ = false;
				}
				else if (gen_.load() == gen)
				{
					tvErr = err;
					got.clear();
					next.clear();
					err.clear();
					if (btValidVideoId(seed_))
					{
						seed_.clear();
						btLog("shorts: seeded anonymous feed failed (%s); using generic anonymous feed", tvErr.c_str());
						if (fetchTvInitial(false, got, next, err, gen, publishFirst))
						{
							ok = true;
							usingTv_ = true;
							personal_ = false;
							usingSearch_ = false;
						}
						else if (gen_.load() == gen)
						{
							tvErr = err;
							got.clear();
							next.clear();
							err.clear();
						}
					}
				}
			}
			if (!ok && gen_.load() == gen)
			{
				std::string iosErr;
				if (fetchSequence("", got, next, iosErr, gen))
				{
					ok = true;
					usingTv_ = false;
					personal_ = false;
					usingSearch_ = false;
					err.clear();
					btLog("shorts: tv feed failed (%s); using ios sequence fallback", tvErr.c_str());
				}
				else if (gen_.load() == gen)
				{
					btLog("shorts: feed sequence failed (%s; %s); trying search fallback", tvErr.c_str(), iosErr.c_str());
					std::string serr;
					std::vector<ShortFeedItem> sop;
					std::string snext;
					if (fetchSearch("", sop, snext, serr, gen))
					{
						ok = true;
						usingSearch_ = true;
						usingTv_ = false;
						personal_ = false;
						got = std::move(sop);
						next = snext;
						err.clear();
					}
					else if (gen_.load() == gen)
					{
						err = tvErr + "; " + iosErr + "; fallback: " + serr;
					}
				}
			}
		}
		else if (doMore)
		{
			if (usingSearch_) ok = fetchSearch(cont, got, next, err, gen);
			else if (usingTv_) ok = fetchTvMore(cont, got, next, err, gen);
			else ok = fetchSequence(cont, got, next, err, gen);
		}
		if ((doInitial || doMore) && gen_.load() != gen)
		{
			std::lock_guard<std::mutex> g(m_);
			if (stop_) break;
			loading_ = false;
			if (doInitial) needInitial = true;
			else wantMore_ = false;
			version_++;
			continue;
		}
		long long dt = btNowMs() - t0;
		{
			std::lock_guard<std::mutex> g(m_);
			if (stop_ || gen_.load() != gen) break;
			loading_ = false;
			if (ok)
			{
				size_t added = 0;
				if (doInitial && earlyFirstPublished) added++;
				if (doInitial && includeSeedItem_ && btValidVideoId(seed_) && seen_.insert(seed_).second &&
				    items_.size() < MAX_FEED_ITEMS)
				{
					items_.push_back(ShortFeedItem{seed_, "", ""});
					added++;
				}
				for (auto& it : got)
				{
					if (items_.size() >= MAX_FEED_ITEMS) break;
					if (!btValidVideoId(it.videoId)) continue;
					if (!seen_.insert(it.videoId).second) continue;
					items_.push_back(std::move(it));
					added++;
				}
				if (doInitial)
				{
					if (added == 0)
					{
						failed_ = true;
						error_ = "No Shorts returned";
						needInitial = true;
						version_++;
						btLog("shorts: feed initial returned no items");
						continue;
					}
					if (items_.size() >= MAX_FEED_ITEMS) { ended_ = true; continuation_.clear(); }
					else if (!next.empty()) { continuation_ = next; ended_ = false; }
					else { continuation_.clear(); ended_ = true; }
					failed_ = false;
					error_.clear();
					wantMore_ = !ended_ && !continuation_.empty();
					retryRequested_ = false;
					version_++;
					btLog("shorts: feed initial in %lld ms items+%zu total=%zu cont=%d ended=%d search=%d tv=%d personal=%d", dt, added,
					      items_.size(), continuation_.empty() ? 0 : 1, ended_ ? 1 : 0, usingSearch_ ? 1 : 0, usingTv_ ? 1 : 0,
					      personal_ ? 1 : 0);
				}
				else
				{
					if (added == 0)
					{
						ended_ = true;
						continuation_.clear();
					}
					else if (items_.size() >= MAX_FEED_ITEMS)
					{
						ended_ = true;
						continuation_.clear();
					}
					else if (!next.empty() && next != cont) continuation_ = next;
					else { ended_ = true; continuation_.clear(); }
					failed_ = false;
					error_.clear();
					version_++;
					btLog("shorts: feed more in %lld ms items+%zu total=%zu cont=%d ended=%d", dt, added, items_.size(),
					      continuation_.empty() ? 0 : 1, ended_ ? 1 : 0);
				}
			}
			else
			{
				failed_ = true;
				error_ = err.empty() ? "Shorts feed failed" : err;
				if (doInitial) needInitial = true;
				else wantMore_ = false;
				version_++;
				btLog("shorts: feed %s failed after %lld ms: %s", doInitial ? "initial" : "more", dt, error_.c_str());
			}
		}
	}
}

// =====================================================================================================
// ShortsPrefetcher
// =====================================================================================================

struct ShortsDlCtx
{
	ShortsPrefetcher* owner = nullptr;
	std::string id;
	FILE* f = nullptr;
	size_t maxBytes = 0;
	long long chunkGot = 0;
	long long totalGot = 0;
	long long rangeTotal = -1;
	long long contentLength = -1;
	bool overflow = false;
	bool cancelled = false;
	int gateMode = 1; // 0 none, 1 download gate, 2 audio prefetch gate

	static size_t writeCb(char* ptr, size_t size, size_t nmemb, void* ud)
	{
		auto* c = (ShortsDlCtx*)ud;
		size_t total = size * nmemb;
		if (c->overflow || c->totalGot + (long long)total > (long long)c->maxBytes)
		{
			c->overflow = true;
			return 0;
		}
		size_t w = fwrite(ptr, 1, total, c->f);
		if (w != total) return 0;
		c->chunkGot += (long long)total;
		c->totalGot += (long long)total;
		return total;
	}

	static size_t headerCb(char* buffer, size_t size, size_t nitems, void* ud)
	{
		auto* c = (ShortsDlCtx*)ud;
		size_t len = size * nitems;
		if (len >= 5 && strncasecmp(buffer, "HTTP/", 5) == 0)
		{
			c->rangeTotal = -1;
			c->contentLength = -1;
			return len;
		}
		static const char* crName = "Content-Range:";
		size_t crLen = strlen(crName);
		if (len > crLen && strncasecmp(buffer, crName, crLen) == 0)
		{
			const char* p = buffer + crLen;
			const char* end = buffer + len;
			while (p < end && (*p == ' ' || *p == '\t')) p++;
			if (end - p > 5 && strncasecmp(p, "bytes", 5) == 0)
			{
				const char* slash = (const char*)memchr(p, '/', (size_t)(end - p));
				if (slash && slash + 1 < end && slash[1] >= '0' && slash[1] <= '9')
					c->rangeTotal = strtoll(slash + 1, nullptr, 10);
			}
			return len;
		}
		static const char* clName = "Content-Length:";
		size_t clLen = strlen(clName);
		if (len > clLen && strncasecmp(buffer, clName, clLen) == 0)
		{
			const char* p = buffer + clLen;
			const char* end = buffer + len;
			while (p < end && (*p == ' ' || *p == '\t')) p++;
			if (p < end && *p >= '0' && *p <= '9') c->contentLength = strtoll(p, nullptr, 10);
			return len;
		}
		return len;
	}

	static int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
	{
		auto* c = (ShortsDlCtx*)ud;
		if (c->owner->abortFlag_.load() || !c->owner->stillWanted(c->id))
		{
			c->cancelled = true;
			return 1;
		}
		// The gate closes when a swipe starts loading the next Short: pause downloads so the streamed Short
		// gets full bandwidth; the worker resets and retries the download once playback settles.
		if (c->gateMode == 1 && !c->owner->downloadGate_.load(std::memory_order_relaxed))
		{
			c->cancelled = true;
			return 1;
		}
		if (c->gateMode == 2 && !c->owner->audioGate_.load(std::memory_order_relaxed))
		{
			c->cancelled = true;
			return 1;
		}
		return 0;
	}
};

void ShortsPrefetcher::cleanupDir()
{
	if (!cacheDir_.empty()) removeAllFilesInDir(cacheDir_);
}

void ShortsPrefetcher::start(const std::string& appRoot, const std::string& stateDir, int quality)
{
	stop();
	appRoot_ = appRoot;
	stateDir_ = stateDir;
	quality_ = quality;
	cacheDir_ = stateDir + "/cache/shorts";
	ensureDir(stateDir + "/cache");
	ensureDir(cacheDir_);
	cleanupDir();
	{
		std::lock_guard<std::mutex> g(m_);
		stop_ = false;
		wakeGen_++;
		abortFlag_.store(false);
		downloadGate_.store(true);
		audioGate_.store(true);
		prefetchIds_.clear();
		keepIds_.clear();
		protectedId_.clear();
		entries_.clear();
		version_.fetch_add(1);
	}
	for (auto& w : workers_) w = std::thread([this] { worker(); });
}

void ShortsPrefetcher::stop()
{
	{
		std::lock_guard<std::mutex> g(m_);
		stop_ = true;
		abortFlag_.store(true);
		wakeGen_++;
	}
	cv_.notify_all();
	for (auto& w : workers_)
		if (w.joinable()) w.join();
	{
		std::lock_guard<std::mutex> g(m_);
		prefetchIds_.clear();
		keepIds_.clear();
		protectedId_.clear();
		entries_.clear();
		abortFlag_.store(false);
		version_.fetch_add(1);
	}
	cleanupDir();
}

void ShortsPrefetcher::cleanupAll()
{
	cleanupDir();
}

void ShortsPrefetcher::setPlan(const std::vector<std::string>& prefetchIds, const std::vector<std::string>& keepIds,
                               const std::string& protectedId)
{
	std::lock_guard<std::mutex> g(m_);
	prefetchIds_.clear();
	for (const auto& id : prefetchIds)
	{
		if (!btValidVideoId(id)) continue;
		if (std::find(prefetchIds_.begin(), prefetchIds_.end(), id) != prefetchIds_.end()) continue;
		prefetchIds_.push_back(id);
		if (prefetchIds_.size() >= 4) break;
	}
	keepIds_.clear();
	for (const auto& id : keepIds)
		if (btValidVideoId(id)) keepIds_.insert(id);
	protectedId_ = btValidVideoId(protectedId) ? protectedId : std::string();
	wakeGen_++;
	cv_.notify_all();
}

bool ShortsPrefetcher::stillWanted(const std::string& id) const
{
	std::lock_guard<std::mutex> g(m_);
	if (stop_) return false;
	return std::find(prefetchIds_.begin(), prefetchIds_.end(), id) != prefetchIds_.end();
}

bool ShortsPrefetcher::isDesired(const std::string& id) const
{
	return stillWanted(id);
}

ShortMediaSnapshot ShortsPrefetcher::stateFor(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	ShortMediaSnapshot s;
	auto it = entries_.find(videoId);
	if (it == entries_.end()) return s;
	const Entry& e = it->second;
	s.state = e.state;
	s.media = e.media;
	s.error = e.error;
	s.resolveMs = e.resolveMs;
	s.downloadMs = e.downloadMs;
	s.bytes = e.bytes;
	s.updatedMs = e.updatedMs;
	if (e.state == ShortPrefetchState::Ready)
	{
		s.videoPath = cacheDir_ + "/" + videoId + ".v.mp4";
		s.audioPath = cacheDir_ + "/" + videoId + ".a.m4a";
	}
	else
	{
		std::string aPath = cacheDir_ + "/" + videoId + ".a.m4a";
		if (access(aPath.c_str(), R_OK) == 0) s.audioPath = aPath;
	}
	return s;
}

bool ShortsPrefetcher::deleteEntryFiles(const std::string& id, bool alsoFinal)
{
	std::string base = cacheDir_ + "/" + id;
	std::string v = base + ".v.mp4", a = base + ".a.m4a";
	unlink((v + ".part").c_str());
	unlink((a + ".part").c_str());
	if (alsoFinal)
	{
		unlink(v.c_str());
		unlink(a.c_str());
	}
	return true;
}

void ShortsPrefetcher::evictLocked()
{
	std::set<std::string> keep;
	for (const auto& id : prefetchIds_) keep.insert(id);
	for (const auto& id : keepIds_) keep.insert(id);
	if (!protectedId_.empty()) keep.insert(protectedId_);
	bool changed = false;
	for (auto it = entries_.begin(); it != entries_.end();)
	{
		if (!keep.count(it->first))
		{
			deleteEntryFiles(it->first, true);
			it = entries_.erase(it);
			changed = true;
		}
		else ++it;
	}
	// Bound total ready bytes; never evict the currently protected/playing item.
	long long total = 0;
	for (const auto& kv : entries_)
		if (kv.second.state == ShortPrefetchState::Ready) total += kv.second.bytes;
	if (total > PREFETCH_BUDGET_BYTES)
	{
		std::vector<std::pair<long long, std::string>> ready;
		for (const auto& kv : entries_)
			if (kv.second.state == ShortPrefetchState::Ready && kv.first != protectedId_)
				ready.push_back({kv.second.updatedMs, kv.first});
		std::sort(ready.begin(), ready.end());
		for (const auto& r : ready)
		{
			if (total <= PREFETCH_BUDGET_BYTES) break;
			auto it = entries_.find(r.second);
			if (it == entries_.end()) continue;
			total -= it->second.bytes;
			deleteEntryFiles(r.second, true);
			Entry e;
			e.state = ShortPrefetchState::None;
			e.updatedMs = btNowMs();
			it->second = e;
			changed = true;
		}
	}
	if (changed) version_.fetch_add(1);
}

bool ShortsPrefetcher::downloadTo(const std::string& id, const std::string& url, const std::string& path, size_t maxBytes,
                                  long long& bytesOut, std::string& err, int gateMode)
{
	bytesOut = 0;
	err.clear();
	if (url.compare(0, 8, "https://") != 0) { err = "non-https media URL"; return false; }
	std::string part = path + ".part";
	unlink(part.c_str());
	int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) { err = "cannot create cache file"; return false; }
	FILE* f = fdopen(fd, "wb");
	if (!f) { close(fd); unlink(part.c_str()); err = "cannot open cache file"; return false; }
	CURL* c = curl_easy_init();
	if (!c) { fclose(f); unlink(part.c_str()); err = "curl init failed"; return false; }
	ShortsDlCtx ctx;
	ctx.owner = this;
	ctx.id = id;
	ctx.f = f;
	ctx.maxBytes = maxBytes;
	ctx.gateMode = gateMode;
	struct curl_slist* hdrs = nullptr;
	hdrs = curl_slist_append(hdrs, "Accept-Encoding: identity");
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, UA_WEB);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 25L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 8L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, ShortsDlCtx::xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctx);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, ShortsDlCtx::writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
	curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, ShortsDlCtx::headerCb);
	curl_easy_setopt(c, CURLOPT_HEADERDATA, &ctx);
	// googlevideo throttles un-ranged GETs (and un-ranged downloads may be small MBs); fetching in 1 MiB Range
	// chunks is ~10-15x faster on the device and keeps progress/cancel granularity fine.
	const long long chunk = 1024 * 1024;
	long long offset = 0;
	bool ok = false;
	std::string lerr;
	for (;;)
	{
		if (ctx.totalGot >= (long long)maxBytes) { lerr = "media too large"; break; }
		long long end = offset + chunk - 1;
		if (end >= (long long)maxBytes) end = (long long)maxBytes - 1;
		char range[64];
		snprintf(range, sizeof range, "%lld-%lld", offset, end);
		ctx.chunkGot = 0;
		ctx.rangeTotal = -1;
		ctx.contentLength = -1;
		curl_easy_setopt(c, CURLOPT_RANGE, range);
		CURLcode rc = curl_easy_perform(c);
		long code = 0;
		curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
		if (ctx.cancelled || abortFlag_.load() || !stillWanted(id)) { lerr = "cancelled"; break; }
		if (rc != CURLE_OK) { lerr = std::string("download: ") + curl_easy_strerror(rc); break; }
		if (ctx.overflow) { lerr = "media too large"; break; }
		if (ctx.rangeTotal > 0 && ctx.rangeTotal > (long long)maxBytes) { lerr = "media too large"; break; }
		if (code == 416)
		{
			ok = ctx.totalGot > 0;
			break;
		}
		if (code == 200)
		{
			// Server ignored Range and returned the full body; accept only from the start.
			if (offset != 0) { lerr = "unexpected HTTP 200"; break; }
			if (ctx.contentLength > (long long)maxBytes) { lerr = "media too large"; break; }
			ok = ctx.totalGot > 0;
			break;
		}
		if (code != 206) { lerr = "media HTTP " + std::to_string(code); break; }
		if (ctx.chunkGot <= 0)
		{
			lerr = "empty media range";
			break;
		}
		offset += ctx.chunkGot;
		if (ctx.rangeTotal > 0 && offset >= ctx.rangeTotal) { ok = true; break; }
	}
	curl_easy_cleanup(c);
	curl_slist_free_all(hdrs);
	bool writeOk = fflush(f) == 0;
	if (writeOk && fsync(fileno(f)) != 0) writeOk = false;
	if (fclose(f) != 0) writeOk = false;
	if (!writeOk)
	{
		unlink(part.c_str());
		err = "could not write cache file";
		return false;
	}
	if (!ok)
	{
		unlink(part.c_str());
		err = lerr.empty() ? "download failed" : lerr;
		return false;
	}
	if (ctx.totalGot <= 0)
	{
		unlink(part.c_str());
		err = "empty media download";
		return false;
	}
	if (rename(part.c_str(), path.c_str()) != 0)
	{
		unlink(part.c_str());
		err = "cannot finalize cache file";
		return false;
	}
	bytesOut = ctx.totalGot;
	return true;
}

void ShortsPrefetcher::worker()
{
	for (;;)
	{
		std::string id;
		{
			std::unique_lock<std::mutex> lk(m_);
			evictLocked();
			if (stop_) break;
			long long now = btNowMs();
			bool found = false;
			for (const auto& pid : prefetchIds_)
			{
				auto it = entries_.find(pid);
				if (it == entries_.end() || it->second.state == ShortPrefetchState::None)
				{
					id = pid;
					found = true;
					break;
				}
			}
			if (!found)
			{
				uint64_t g = wakeGen_;
				cv_.wait(lk, [&] { return stop_ || wakeGen_ != g; });
				continue;
			}
			Entry e;
			e.state = ShortPrefetchState::Resolving;
			e.updatedMs = now;
			entries_[id] = e;
			version_.fetch_add(1);
		}
		auto markState = [&](ShortPrefetchState st, const std::string& err, long long resolveMs, long long downloadMs,
		                     long long bytes, const ResolvedMedia& media) {
			std::lock_guard<std::mutex> g(m_);
			auto it = entries_.find(id);
			if (it == entries_.end()) return;
			bool audioTried = it->second.audioTried;
			Entry e;
			e.state = st;
			e.error = err;
			e.resolveMs = resolveMs;
			e.downloadMs = downloadMs;
			e.bytes = bytes;
			e.media = media;
			e.updatedMs = btNowMs();
			e.audioTried = (st == ShortPrefetchState::Failed) ? true : audioTried;
			if (st == ShortPrefetchState::Failed) e.failedAt = e.updatedMs;
			it->second = e;
			version_.fetch_add(1);
		};
		auto resetNone = [&] {
			std::lock_guard<std::mutex> g(m_);
			auto it = entries_.find(id);
			if (it == entries_.end()) return;
			Entry e;
			e.state = ShortPrefetchState::None;
			e.updatedMs = btNowMs();
			it->second = e;
			version_.fetch_add(1);
		};

		long long tRes0 = btNowMs();
		ResolvedMedia media;
		std::string err;
		bool cancelled = false;
		bool ok = false;
		{
			HttpCancel pcancel;
			pcancel.abortFlag = &abortFlag_;
			pcancel.prefetchOwner = this;
			pcancel.prefetchId = &id;
			if (resolvePrefetchFast(stateDir_, id, quality_, pcancel, media, err))
			{
				ok = true;
			}
			else if (abortFlag_.load() || !stillWanted(id))
			{
				cancelled = true;
			}
			else
			{
				std::string fastErr = err;
				btLog("shorts: prefetch %s fast resolver fallback (%s)", id.c_str(), fastErr.c_str());
				err.clear();
				Extractor ex;
				std::string watchUrl = "https://www.youtube.com/watch?v=" + id;
				bool started = ex.start(watchUrl, appRoot_, quality_, err, 0, stateDir_, true, true, false);
				if (!started)
				{
					if (abortFlag_.load() || !stillWanted(id)) cancelled = true;
				}
				else
				{
					for (;;)
					{
						if (abortFlag_.load() || !stillWanted(id)) ex.cancel();
						ex.poll();
						Extractor::Status st = ex.status();
						if (st == Extractor::Status::Running)
						{
							usleep(15000);
							continue;
						}
						if (st == Extractor::Status::Done)
						{
							if (abortFlag_.load() || !stillWanted(id)) cancelled = true;
							else ok = true;
						}
						else
						{
							if (ex.error() == "Cancelled" || abortFlag_.load() || !stillWanted(id)) cancelled = true;
							else { err = ex.error(); ok = false; }
						}
						break;
					}
				}
				if (ok) media = ex.media();
				else if (!cancelled)
					btLog("shorts: prefetch %s python resolver failed (%s)", id.c_str(), err.c_str());
			}
		}
		if (cancelled)
		{
			resetNone();
			if (abortFlag_.load()) break;
			continue;
		}
		if (!ok)
		{
			markState(ShortPrefetchState::Failed, err.empty() ? "resolve failed" : err, 0, 0, 0, ResolvedMedia{});
			btLog("shorts: error request=prefetch attempt=1 id=%s cause=%s", id.c_str(), err.empty() ? "resolve failed" : err.c_str());
			continue;
		}
		if (media.videoId != id || media.videoUrl.empty() || media.audioUrl.empty())
		{
			markState(ShortPrefetchState::Failed, "resolver returned incomplete media", 0, 0, 0, ResolvedMedia{});
			continue;
		}
		long long resolveMs = btNowMs() - tRes0;
		if (media.duration > MAX_PREFETCH_DURATION)
		{
			markState(ShortPrefetchState::Failed, "too long to prefetch", resolveMs, 0, 0, media);
			btLog("shorts: prefetch %s skipped (duration=%.0f s > %.0f s)", id.c_str(), media.duration, MAX_PREFETCH_DURATION);
			continue;
		}
		// Publish the resolved stream URLs immediately (while still Resolving/download-waiting) so a swipe to
		// this Short can start playing its stream without running the resolver again.
		{
			std::lock_guard<std::mutex> g(m_);
			auto it = entries_.find(id);
			if (it != entries_.end())
			{
				it->second.media = media;
				it->second.resolveMs = resolveMs;
				it->second.updatedMs = btNowMs();
				version_.fetch_add(1);
			}
		}
		if (abortFlag_.load() || !stillWanted(id))
		{
			resetNone();
			if (abortFlag_.load()) break;
			continue;
		}
		// Prefetch the small audio track first (once the current Short has loaded), so a swipe to this Short can
		// open the local audio with the streaming video without waiting for remote audio or playing silent.
		bool audioReady = false;
		long long audioBytes = 0;
		{
			std::string pathA = cacheDir_ + "/" + id + ".a.m4a";
			bool audioCancelled = false;
			for (;;)
			{
				if (abortFlag_.load() || !stillWanted(id)) { audioCancelled = true; break; }
				bool earlierAudioBusy = false;
				{
					std::lock_guard<std::mutex> g(m_);
					for (const auto& pid : prefetchIds_)
					{
						if (pid == id) break;
						auto it = entries_.find(pid);
						if (it != entries_.end() && !it->second.audioTried) { earlierAudioBusy = true; break; }
					}
				}
				if (!earlierAudioBusy) break;
				usleep(15000);
			}
			if (!audioCancelled)
			{
				for (;;)
				{
					while (!audioGate_.load(std::memory_order_relaxed) && !abortFlag_.load() && stillWanted(id)) usleep(15000);
					if (abortFlag_.load() || !stillWanted(id)) { audioCancelled = true; break; }
					{
						std::unique_lock<std::mutex> al(audioM_);
						if (abortFlag_.load() || !stillWanted(id)) { audioCancelled = true; break; }
						if (!audioGate_.load(std::memory_order_relaxed)) continue;
						std::string aerr;
						long long abytes = 0;
						bool aok = downloadTo(id, media.audioUrl, pathA, MAX_AUDIO_BYTES, abytes, aerr, 2);
						if (!aok && aerr == "cancelled" && !abortFlag_.load() && stillWanted(id)) continue;
						if (aok)
						{
							audioReady = true;
							audioBytes = abytes;
							if (getenv("BT_DEBUG")) btLog("shorts: prefetch %s audio cached bytes=%lld", id.c_str(), abytes);
						}
						{
							std::lock_guard<std::mutex> g(m_);
							auto it = entries_.find(id);
							if (it != entries_.end()) { it->second.audioTried = true; it->second.updatedMs = btNowMs(); }
						}
					}
					break;
				}
			}
			if (audioCancelled)
			{
				resetNone();
				if (abortFlag_.load()) break;
				continue;
			}
		}
		// Downloads run one at a time in swipe order so the next Short finishes first, while the prefetch workers
		// resolve upcoming Shorts concurrently and wait here once resolved. If the download gate closes mid-flight
		// (a swipe started loading another Short), keep the resolved URLs and retry the download once settled.
		bool cancelledOuter = false;
		for (;;)
		{
			for (;;)
			{
				if (abortFlag_.load() || !stillWanted(id)) break;
				bool earlierBusy = false;
				{
					std::lock_guard<std::mutex> g(m_);
					for (const auto& pid : prefetchIds_)
					{
						if (pid == id) break;
						auto it = entries_.find(pid);
						if (it == entries_.end() || it->second.state == ShortPrefetchState::None ||
						    it->second.state == ShortPrefetchState::Resolving ||
						    it->second.state == ShortPrefetchState::Downloading)
						{
							earlierBusy = true;
							break;
						}
					}
				}
				if (!earlierBusy) break;
				usleep(15000);
			}
			while (!downloadGate_.load(std::memory_order_relaxed) && !abortFlag_.load() && stillWanted(id)) usleep(15000);
			if (abortFlag_.load() || !stillWanted(id))
			{
				resetNone();
				cancelledOuter = true;
				break;
			}
			std::unique_lock<std::mutex> dl(downloadM_);
			if (abortFlag_.load() || !stillWanted(id))
			{
				dl.unlock();
				resetNone();
				cancelledOuter = true;
				break;
			}
			if (!downloadGate_.load(std::memory_order_relaxed))
			{
				dl.unlock();
				continue;
			}
			{
				std::lock_guard<std::mutex> g(m_);
				auto it = entries_.find(id);
				if (it != entries_.end())
				{
					it->second.state = ShortPrefetchState::Downloading;
					it->second.media = media;
					it->second.resolveMs = resolveMs;
					it->second.updatedMs = btNowMs();
					version_.fetch_add(1);
				}
			}
			long long tDl0 = btNowMs();
			std::string pathV = cacheDir_ + "/" + id + ".v.mp4";
			std::string pathA = cacheDir_ + "/" + id + ".a.m4a";
			long long bytesV = 0, bytesA = audioBytes;
			std::string errV, errA;
			bool dlOkV = false, dlOkA = audioReady;
			if (audioReady)
			{
				dlOkV = downloadTo(id, media.videoUrl, pathV, MAX_VIDEO_BYTES, bytesV, errV, 1);
			}
			else
			{
				std::thread audioThr([&] { dlOkA = downloadTo(id, media.audioUrl, pathA, MAX_AUDIO_BYTES, bytesA, errA, 1); });
				dlOkV = downloadTo(id, media.videoUrl, pathV, MAX_VIDEO_BYTES, bytesV, errV, 1);
				audioThr.join();
				if (dlOkA)
				{
					audioReady = true;
					audioBytes = bytesA;
					std::lock_guard<std::mutex> g(m_);
					auto it = entries_.find(id);
					if (it != entries_.end()) { it->second.audioTried = true; it->second.updatedMs = btNowMs(); }
				}
			}
			bool dlOk = dlOkV && dlOkA;
			std::string dlErr = !errV.empty() ? errV : errA;
			bool dlCancelled = abortFlag_.load() || !stillWanted(id) || errV == "cancelled" || errA == "cancelled";
			if (!dlOk || dlCancelled)
			{
				unlink(pathV.c_str());
				unlink((pathV + ".part").c_str());
				if (!audioReady)
				{
					unlink(pathA.c_str());
					unlink((pathA + ".part").c_str());
				}
				if (dlCancelled && !abortFlag_.load() && stillWanted(id))
				{
					markState(ShortPrefetchState::Resolving, "", resolveMs, 0, 0, media);
					dl.unlock();
					continue;
				}
				if (dlCancelled)
				{
					dl.unlock();
					resetNone();
					cancelledOuter = true;
					break;
				}
				markState(ShortPrefetchState::Failed, dlErr.empty() ? "download failed" : dlErr, resolveMs, 0, 0, media);
				btLog("shorts: error request=prefetch attempt=1 id=%s cause=download failed after %lld ms: %s", id.c_str(), btNowMs() - tDl0, dlErr.c_str());
				break;
			}
			long long downloadMs = btNowMs() - tDl0;
			markState(ShortPrefetchState::Ready, "", resolveMs, downloadMs, bytesV + audioBytes, media);
			btLog("shorts: prefetch %s ready total=%lld ms resolve=%lld download=%lld bytes=%lld", id.c_str(),
			      resolveMs + downloadMs, resolveMs, downloadMs, bytesV + audioBytes);
			break;
		}
		if (cancelledOuter && abortFlag_.load()) break;
	}
}

// =====================================================================================================
// ShortsComments
// =====================================================================================================

namespace {

void collectCommentPayloads(const JsonValue& v, std::map<std::string, YtComment>& byKey, std::map<std::string, YtComment>& byId,
                            int depth = 0)
{
	if (depth > 55) return;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* cp = v.get("commentEntityPayload"); cp && cp->type == JsonValue::Object)
		{
			YtComment c;
			const JsonValue* props = cp->get("properties");
			const JsonValue* author = cp->get("author");
			const JsonValue* toolbar = cp->get("toolbar");
			if (props)
			{
				if (const std::string* id = props->getStr("commentId")) c.id = *id;
				if (const JsonValue* content = props->get("content"))
				{
					if (const std::string* s = content->getStr("content")) c.text = *s;
					else c.text = jtext(content);
				}
				if (const std::string* p = props->getStr("publishedTime")) c.published = *p;
			}
			if (author)
				if (const std::string* a = author->getStr("displayName")) c.author = *a;
			if (toolbar)
			{
				const std::string* lk = toolbar->getStr("likeCountNotliked");
				if (!lk || lk->empty()) lk = toolbar->getStr("likeCountLiked");
				if (lk) c.likes = *lk;
				if (const std::string* rc = toolbar->getStr("replyCount")) c.replies = *rc;
			}
			btTrim(c.text);
			btTrim(c.author);
			btTrim(c.published);
			btTrim(c.likes);
			btTrim(c.replies);
			if (c.text.size() > 2400)
			{
				c.text.resize(2400);
				while (!c.text.empty() && ((unsigned char)c.text.back() & 0xC0) == 0x80) c.text.pop_back();
			}
			if (c.author.size() > 120) c.author.resize(120);
			if (const std::string* k = cp->getStr("key")) byKey[*k] = c;
			if (!c.id.empty()) byId[c.id] = c;
		}
		for (const auto& kv : v.obj) collectCommentPayloads(kv.second, byKey, byId, depth + 1);
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr) collectCommentPayloads(x, byKey, byId, depth + 1);
	}
}

const YtComment* findPayload(const std::map<std::string, YtComment>& byKey, const std::map<std::string, YtComment>& byId,
                             const std::string& key, const std::string& cid)
{
	if (!key.empty())
	{
		auto it = byKey.find(key);
		if (it != byKey.end()) return &it->second;
	}
	if (!cid.empty())
	{
		auto it = byId.find(cid);
		if (it != byId.end()) return &it->second;
	}
	return nullptr;
}

bool parseCommentNode(const JsonValue& node, const std::map<std::string, YtComment>& byKey,
                      const std::map<std::string, YtComment>& byId, YtComment& out)
{
	const JsonValue* cvm = node.get("commentViewModel");
	if (!cvm || cvm->type != JsonValue::Object) return false;
	if (const JsonValue* inner = cvm->get("commentViewModel"); inner && inner->type == JsonValue::Object) cvm = inner;
	std::string key, cid;
	if (const std::string* k = cvm->getStr("commentKey")) key = *k;
	if (const std::string* i = cvm->getStr("commentId")) cid = *i;
	const YtComment* src = findPayload(byKey, byId, key, cid);
	if (!src) return false;
	out = *src;
	if (out.id.empty()) out.id = cid.empty() ? key : cid;
	return true;
}

void collectPendingRepliesInline(const JsonValue& crr, const std::map<std::string, YtComment>& byKey,
                                 const std::map<std::string, YtComment>& byId, YtComment& parent)
{
	const JsonValue* contents = crr.get("contents");
	if (!contents || contents->type != JsonValue::Array) return;
	for (const auto& item : contents->arr)
	{
		YtComment r;
		if (!parseCommentNode(item, byKey, byId, r)) continue;
		if (parent.replyList.size() >= MAX_REPLIES_PER_THREAD) break;
		bool dup = false;
		for (const auto& x : parent.replyList) if (x.id == r.id) { dup = true; break; }
		if (!dup) parent.replyList.push_back(std::move(r));
	}
}

void collectCommentThreads(const JsonValue& v, const std::map<std::string, YtComment>& byKey,
                           const std::map<std::string, YtComment>& byId, std::vector<YtComment>& out, std::set<std::string>& seen,
                           int depth = 0)
{
	if (depth > 55) return;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* tr = v.get("commentThreadRenderer"))
		{
			// Newer WEB next responses surface comment text in frameworkUpdates payloads; the thread carries keys.
			YtComment c;
			if (parseCommentNode(*tr, byKey, byId, c))
			{
				if (const JsonValue* replies = tr->get("replies"))
				{
					if (const JsonValue* crr = replies->get("commentRepliesRenderer"))
					{
						if (const JsonValue* vr = crr->get("viewReplies"))
						{
							if (const JsonValue* br = vr->get("buttonRenderer"))
								c.replies = jtext(br->get("text"));
						}
						collectPendingRepliesInline(*crr, byKey, byId, c);
						std::string tok = findFirstToken(*crr);
						if (validToken(tok) && c.replyList.size() < MAX_REPLIES_PER_THREAD) c.replyToken = tok;
					}
				}
				if (!c.replyToken.empty()) c.repliesState = 1;
				else if (!c.replyList.empty()) c.repliesState = 3;
				if (!c.replyToken.empty() && c.replyList.size() >= MAX_REPLIES_PER_THREAD) { c.replyToken.clear(); c.repliesState = 3; c.repliesTruncated = true; }
				if (!c.id.empty() && seen.insert(c.id).second) out.push_back(std::move(c));
			}
			return; // don't descend into replies
		}
		for (const auto& kv : v.obj) collectCommentThreads(kv.second, byKey, byId, out, seen, depth + 1);
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr) collectCommentThreads(x, byKey, byId, out, seen, depth + 1);
	}
}

void collectReplyItems(const JsonValue& v, const std::map<std::string, YtComment>& byKey,
                       const std::map<std::string, YtComment>& byId, std::vector<YtComment>& out, std::set<std::string>& seen,
                       int depth = 0)
{
	if (depth > 55) return;
	if (v.type == JsonValue::Object)
	{
		if (v.get("commentViewModel"))
		{
			YtComment c;
			if (parseCommentNode(v, byKey, byId, c) && !c.id.empty() && seen.insert(c.id).second) out.push_back(std::move(c));
			return;
		}
		for (const auto& kv : v.obj)
		{
			if (kv.first == "frameworkUpdates" || kv.first == "responseContext") continue;
			collectReplyItems(kv.second, byKey, byId, out, seen, depth + 1);
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr) collectReplyItems(x, byKey, byId, out, seen, depth + 1);
	}
}

void collectTopContinuationTokens(const JsonValue& v, std::vector<std::string>& toks, int depth = 0)
{
	if (depth > 55) return;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* cir = v.get("continuationItemRenderer"))
		{
			std::string t = findFirstToken(*cir);
			if (!t.empty()) toks.push_back(t);
			return;
		}
		for (const auto& kv : v.obj)
		{
			// Top-level comment threads and their reply continuations are not the "load more comments" token.
			if (kv.first == "commentThreadRenderer" || kv.first == "commentRepliesRenderer" || kv.first == "replies") continue;
			collectTopContinuationTokens(kv.second, toks, depth + 1);
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr) collectTopContinuationTokens(x, toks, depth + 1);
	}
}

struct CommentsPage
{
	std::vector<YtComment> items;
	std::string nextToken;
};

void parseCommentsPage(const JsonValue& root, CommentsPage& page)
{
	std::map<std::string, YtComment> byKey, byId;
	collectCommentPayloads(root, byKey, byId);
	std::set<std::string> seen;
	collectCommentThreads(root, byKey, byId, page.items, seen);
	std::vector<std::string> toks;
	collectTopContinuationTokens(root, toks);
	for (auto it = toks.rbegin(); it != toks.rend(); ++it)
	{
		if (validToken(*it)) { page.nextToken = *it; break; }
	}
}

void parseReplyPage(const JsonValue& root, std::vector<YtComment>& out, std::string& nextToken)
{
	std::map<std::string, YtComment> byKey, byId;
	collectCommentPayloads(root, byKey, byId);
	std::set<std::string> seen;
	collectReplyItems(root, byKey, byId, out, seen);
	std::vector<std::string> toks;
	collectTopContinuationTokens(root, toks);
	for (auto it = toks.rbegin(); it != toks.rend(); ++it)
	{
		if (validToken(*it)) { nextToken = *it; break; }
	}
}

bool extractCommentsToken(const JsonValue& root, std::string& token, bool& disabled, std::string& reason)
{
	std::vector<std::string> tokens;
	bool foundPanel = false;
	std::function<void(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) {
		if (depth > 50 || foundPanel) return;
		if (v.type == JsonValue::Object)
		{
			if (const JsonValue* panel = v.get("engagementPanelSectionListRenderer"); panel && panel->type == JsonValue::Object)
			{
				const std::string* tid = panel->getStr("targetId");
				if (tid && *tid == "engagement-panel-comments-section")
				{
					foundPanel = true;
					std::vector<std::string> panelToks;
					std::function<void(const JsonValue&, int)> tw = [&](const JsonValue& x, int d) {
						if (d > 50) return;
						if (x.type == JsonValue::Object)
						{
							if (const JsonValue* cc = x.get("continuationCommand"))
								if (const std::string* t = cc->getStr("token"))
									if (validToken(*t)) panelToks.push_back(*t);
							for (const auto& kv : x.obj) tw(kv.second, d + 1);
						}
						else if (x.type == JsonValue::Array)
							for (const auto& y : x.arr) tw(y, d + 1);
					};
					tw(*panel, 0);
					tokens.swap(panelToks);
					return;
				}
			}
			for (const auto& kv : v.obj)
			{
				walk(kv.second, depth + 1);
				if (foundPanel) return;
			}
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr)
			{
				walk(x, depth + 1);
				if (foundPanel) return;
			}
		}
	};
	walk(root, 0);
	if (!foundPanel || tokens.empty())
	{
		disabled = true;
		reason = "Comments are turned off";
		return false;
	}
	disabled = false;
	token = tokens.back();
	reason.clear();
	return true;
}

std::string webNextBody(const std::string& key, const std::string& value)
{
	return std::string("{") + WEB_CTX + ",\"" + key + "\":\"" + jsonEscape(value) + "\"}";
}

} // namespace

void ShortsComments::wake()
{
	cv_.notify_all();
}

void ShortsComments::start()
{
	stop();
	{
		std::lock_guard<std::mutex> g(m_);
		stop_ = false;
		started_ = true;
		job_ = Job{};
		cache_.clear();
		touchSeq_ = 0;
		version_.fetch_add(1);
		jobGen_.fetch_add(1);
	}
	thread_ = std::thread([this] { worker(); });
}

void ShortsComments::stop()
{
	{
		std::lock_guard<std::mutex> g(m_);
		stop_ = true;
		job_.valid = false;
		jobGen_.fetch_add(1);
	}
	cv_.notify_all();
	if (thread_.joinable()) thread_.join();
	std::lock_guard<std::mutex> g(m_);
	started_ = false;
	cache_.clear();
	version_.fetch_add(1);
}

void ShortsComments::open(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return;
	std::lock_guard<std::mutex> g(m_);
	if (!started_ || stop_) return;
	auto it = cache_.find(videoId);
	if (it != cache_.end())
	{
		ShortCommentsState st = it->second.state;
		if (st == ShortCommentsState::Loading || st == ShortCommentsState::More || st == ShortCommentsState::Ready ||
		    st == ShortCommentsState::Disabled)
		{
			it->second.touched = ++touchSeq_;
			return;
		}
	}
	if (it == cache_.end() && cache_.size() >= MAX_COMMENT_CACHE)
	{
		std::string victim;
		uint64_t oldest = UINT64_MAX;
		for (const auto& kv : cache_)
		{
			if (kv.second.state == ShortCommentsState::Loading || kv.second.state == ShortCommentsState::More) continue;
			if (kv.second.touched < oldest) { oldest = kv.second.touched; victim = kv.first; }
		}
		if (!victim.empty()) cache_.erase(victim);
	}
	Entry e;
	if (it != cache_.end() && (it->second.state == ShortCommentsState::Failed || it->second.state == ShortCommentsState::None))
	{
		e = it->second;
		e.state = ShortCommentsState::Loading;
		e.error.clear();
	}
	else e.state = ShortCommentsState::Loading;
	e.touched = ++touchSeq_;
	cache_[videoId] = std::move(e);
	uint64_t gen = jobGen_.fetch_add(1) + 1;
	job_ = Job{gen, videoId, "", 0, true};
	version_.fetch_add(1);
	cv_.notify_all();
}

void ShortsComments::loadMore(const std::string& videoId)
{
	std::lock_guard<std::mutex> g(m_);
	if (!started_ || stop_) return;
	auto it = cache_.find(videoId);
	if (it == cache_.end()) return;
	if (it->second.state != ShortCommentsState::Ready) return;
	if (it->second.nextToken.empty() || !it->second.error.empty()) return;
	if (it->second.comments.size() >= MAX_COMMENTS)
	{
		it->second.nextToken.clear();
		version_.fetch_add(1);
		return;
	}
	it->second.state = ShortCommentsState::More;
	it->second.touched = ++touchSeq_;
	uint64_t gen = jobGen_.fetch_add(1) + 1;
	job_ = Job{gen, videoId, "", 1, true};
	version_.fetch_add(1);
	cv_.notify_all();
}

void ShortsComments::retryMore(const std::string& videoId)
{
	std::lock_guard<std::mutex> g(m_);
	if (!started_ || stop_) return;
	auto it = cache_.find(videoId);
	if (it == cache_.end()) return;
	if (it->second.state != ShortCommentsState::Ready) return;
	if (it->second.nextToken.empty()) return;
	if (it->second.comments.size() >= MAX_COMMENTS) return;
	it->second.error.clear();
	it->second.state = ShortCommentsState::More;
	it->second.touched = ++touchSeq_;
	uint64_t gen = jobGen_.fetch_add(1) + 1;
	job_ = Job{gen, videoId, "", 1, true};
	version_.fetch_add(1);
	cv_.notify_all();
}

void ShortsComments::requestReplies(const std::string& videoId, const std::string& commentId)
{
	if (!btValidVideoId(videoId) || commentId.empty()) return;
	std::lock_guard<std::mutex> g(m_);
	if (!started_ || stop_) return;
	auto it = cache_.find(videoId);
	if (it == cache_.end()) return;
	Entry& e = it->second;
	if (e.state != ShortCommentsState::Ready && e.state != ShortCommentsState::More) return;
	for (const auto& c : e.comments)
	{
		if (c.id != commentId) continue;
		if (c.repliesState == 2) return; // already loading
		if (c.replyToken.empty()) return; // nothing more to load
		if (c.replyList.size() >= MAX_REPLIES_PER_THREAD || e.totalReplies >= (int)MAX_TOTAL_REPLIES) return;
		e.touched = ++touchSeq_;
		uint64_t gen = jobGen_.fetch_add(1) + 1;
		job_ = Job{gen, videoId, commentId, 2, true};
		cv_.notify_all();
		return;
	}
}

ShortCommentsSnapshot ShortsComments::snapshot(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	ShortCommentsSnapshot s;
	auto it = cache_.find(videoId);
	if (it == cache_.end()) return s;
	const Entry& e = it->second;
	s.state = e.state;
	s.comments = e.comments;
	s.hasMore = !e.nextToken.empty() && e.state != ShortCommentsState::Disabled;
	s.error = e.error;
	return s;
}

bool ShortsComments::isCancelled(uint64_t gen) const
{
	return jobGen_.load() != gen;
}

bool ShortsComments::fetchRepliesFor(const std::string& videoId, const std::string& commentId, uint64_t gen)
{
	if (isCancelled(gen)) return false;
	std::string token;
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(videoId);
		if (it == cache_.end()) return false;
		Entry& e = it->second;
		bool found = false;
		for (auto& c : e.comments)
		{
			if (c.id != commentId) continue;
			found = true;
			if (c.replyToken.empty() || c.repliesState == 2) return false;
			if (c.replyList.size() >= MAX_REPLIES_PER_THREAD || e.totalReplies >= (int)MAX_TOTAL_REPLIES)
			{
				c.replyToken.clear();
				c.repliesTruncated = true;
				c.repliesState = 3;
				version_.fetch_add(1);
				return true;
			}
			token = c.replyToken;
			c.repliesState = 2;
			e.touched = ++touchSeq_;
			break;
		}
		if (!found) return false;
		version_.fetch_add(1);
	}
	const std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 1", std::string("X-YouTube-Client-Version: ") + WEB_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	long long t0 = btNowMs();
	HttpCancel cancel{&jobGen_, gen};
	std::string resp, err;
	bool ok = httpPost("https://www.youtube.com/youtubei/v1/next?prettyPrint=false", webNextBody("continuation", token),
	                   headers, UA_WEB, resp, err, cancel, 12, true, CURL_HTTP_VERSION_1_1);
	auto finishState = [&](int newState) {
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(videoId);
		if (it == cache_.end()) return;
		for (auto& c : it->second.comments)
		{
			if (c.id != commentId) continue;
			if (c.repliesState != 2) return;
			c.repliesState = newState;
			version_.fetch_add(1);
			return;
		}
	};
	auto restoreCancel = [&] {
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(videoId);
		if (it == cache_.end()) return;
		for (auto& c : it->second.comments)
		{
			if (c.id != commentId || c.repliesState != 2) continue;
			c.repliesState = c.replyList.empty() ? 1 : 3;
			version_.fetch_add(1);
			return;
		}
	};
	if (isCancelled(gen))
	{
		restoreCancel();
		return false;
	}
	if (!ok)
	{
		finishState(4);
		btLog("shorts: comments %s replies failed: %s", videoId.c_str(), err.c_str());
		return false;
	}
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr))
	{
		finishState(4);
		return false;
	}
	std::vector<YtComment> got;
	std::string next;
	parseReplyPage(root, got, next);
	if (isCancelled(gen))
	{
		restoreCancel();
		return false;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(videoId);
		if (it == cache_.end()) return true;
		Entry& e = it->second;
		YtComment* target = nullptr;
		for (auto& c : e.comments)
			if (c.id == commentId) { target = &c; break; }
		if (!target || target->repliesState != 2) return true;
		std::set<std::string> have;
		for (const auto& r : target->replyList) have.insert(r.id);
		size_t added = 0;
		for (auto& r : got)
		{
			if (target->replyList.size() >= MAX_REPLIES_PER_THREAD || e.totalReplies >= (int)MAX_TOTAL_REPLIES)
			{
				target->repliesTruncated = true;
				break;
			}
			if (!r.id.empty() && !have.insert(r.id).second) continue;
			target->replyList.push_back(std::move(r));
			e.totalReplies++;
			added++;
		}
		if (!next.empty() && target->replyList.size() < MAX_REPLIES_PER_THREAD && e.totalReplies < (int)MAX_TOTAL_REPLIES && !got.empty())
		{
			target->replyToken = next;
		}
		else
		{
			if (!next.empty()) target->repliesTruncated = true;
			target->replyToken.clear();
		}
		target->repliesState = added > 0 || !target->replyList.empty() ? 3 : 1;
		if (got.empty() && added == 0 && target->replyList.empty()) target->repliesState = 4;
		version_.fetch_add(1);
		btLog("shorts: comments %s replies +%zu shown=%zu more=%d in %lld ms", videoId.c_str(), added, target->replyList.size(),
		      target->replyToken.empty() ? 0 : 1, btNowMs() - t0);
	}
	return true;
}

bool ShortsComments::httpCommentsJob(const Job& job, std::string& err)
{
	uint64_t gen = job.gen;
	if (job.kind == 2)
	{
		return fetchRepliesFor(job.videoId, job.targetId, gen);
	}
	HttpCancel cancel{&jobGen_, gen};
	const std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"X-YouTube-Client-Name: 1", std::string("X-YouTube-Client-Version: ") + WEB_VERSION,
		"Accept-Language: en-US,en;q=0.9"};
	auto publishFailed = [&](const std::string& msg) {
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(job.videoId);
		if (it == cache_.end()) return;
		if (job.kind == 1)
		{
			if (it->second.state == ShortCommentsState::More)
			{
				it->second.state = ShortCommentsState::Ready;
				it->second.error = msg;
				version_.fetch_add(1);
			}
		}
		else if (it->second.state == ShortCommentsState::Loading)
		{
			it->second.state = ShortCommentsState::Failed;
			it->second.error = msg;
			version_.fetch_add(1);
		}
	};
	auto cancelledReset = [&] {
		auto it = cache_.find(job.videoId);
		if (it == cache_.end()) return;
		if (it->second.state == ShortCommentsState::Loading)
		{
			it->second.state = ShortCommentsState::None;
			version_.fetch_add(1);
		}
		else if (it->second.state == ShortCommentsState::More)
		{
			it->second.state = ShortCommentsState::Ready;
			version_.fetch_add(1);
		}
	};
	long long t0 = btNowMs();
	if (job.kind == 0)
	{
		std::string resp;
		if (!httpPost("https://www.youtube.com/youtubei/v1/next?prettyPrint=false", webNextBody("videoId", job.videoId), headers,
		              UA_WEB, resp, err, cancel, 12, true, CURL_HTTP_VERSION_1_1))
		{
			if (isCancelled(gen)) { cancelledReset(); return false; }
			publishFailed(err.empty() ? "Could not load comments" : "Could not load comments: " + err);
			btLog("shorts: comments %s next failed: %s", job.videoId.c_str(), err.c_str());
			return false;
		}
		JsonValue root;
		std::string perr;
		if (!btParseJson(resp, root, perr))
		{
			publishFailed("Could not parse comments page");
			return false;
		}
		long long tToken = btNowMs();
		std::string token, reason;
		bool disabled = false;
		if (!extractCommentsToken(root, token, disabled, reason))
		{
			if (isCancelled(gen)) { cancelledReset(); return false; }
			std::lock_guard<std::mutex> g(m_);
			auto it = cache_.find(job.videoId);
			if (it != cache_.end() && it->second.state == ShortCommentsState::Loading)
			{
				it->second.state = disabled ? ShortCommentsState::Disabled : ShortCommentsState::Failed;
				it->second.error = reason;
				version_.fetch_add(1);
			}
			btLog("shorts: comments %s unavailable: %s", job.videoId.c_str(), reason.c_str());
			return true;
		}
		std::string resp2;
		std::string err2;
		if (!httpPost("https://www.youtube.com/youtubei/v1/next?prettyPrint=false", webNextBody("continuation", token), headers,
		              UA_WEB, resp2, err2, cancel, 12, true, CURL_HTTP_VERSION_1_1))
		{
			if (isCancelled(gen)) { cancelledReset(); return false; }
			publishFailed(err2.empty() ? "Could not load comments" : "Could not load comments: " + err2);
			btLog("shorts: comments %s page failed: %s", job.videoId.c_str(), err2.c_str());
			return false;
		}
		JsonValue pageRoot;
		if (!btParseJson(resp2, pageRoot, perr))
		{
			publishFailed("Could not parse comments");
			return false;
		}
		CommentsPage page;
		parseCommentsPage(pageRoot, page);
		if (isCancelled(gen)) { cancelledReset(); return false; }
		long long tDone = btNowMs();
		{
			std::lock_guard<std::mutex> g(m_);
			auto it = cache_.find(job.videoId);
			if (it != cache_.end() && it->second.state == ShortCommentsState::Loading)
			{
				it->second.comments.clear();
				it->second.seen.clear();
				for (auto& c : page.items)
				{
					if (it->second.comments.size() >= MAX_COMMENTS) break;
					if (it->second.seen.insert(c.id).second) it->second.comments.push_back(std::move(c));
				}
				it->second.nextToken = page.nextToken;
				it->second.state = ShortCommentsState::Ready;
				it->second.error.clear();
				it->second.totalReplies = 0;
				version_.fetch_add(1);
				btLog("shorts: comments %s loaded %zu items more=%d token_wait=%lld ms page=%lld ms", job.videoId.c_str(),
				      it->second.comments.size(), it->second.nextToken.empty() ? 0 : 1, tToken - t0, tDone - tToken);
			}
		}
		return true;
	}
	// job.kind == 1: load more top-level comments
	std::string token;
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(job.videoId);
		if (it == cache_.end()) return false;
		if (it->second.state != ShortCommentsState::More) return false;
		token = it->second.nextToken;
		if (token.empty())
		{
			it->second.state = ShortCommentsState::Ready;
			version_.fetch_add(1);
			return true;
		}
	}
	std::string resp;
	if (!httpPost("https://www.youtube.com/youtubei/v1/next?prettyPrint=false", webNextBody("continuation", token), headers, UA_WEB,
	              resp, err, cancel, 12, true, CURL_HTTP_VERSION_1_1))
	{
		if (isCancelled(gen)) { cancelledReset(); return false; }
		publishFailed("Could not load more comments");
		btLog("shorts: comments %s more failed: %s", job.videoId.c_str(), err.c_str());
		return false;
	}
	JsonValue pageRoot;
	std::string perr;
	if (!btParseJson(resp, pageRoot, perr))
	{
		publishFailed("Could not parse comments");
		return false;
	}
	CommentsPage page;
	parseCommentsPage(pageRoot, page);
	if (isCancelled(gen)) { cancelledReset(); return false; }
	long long tDone = btNowMs();
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = cache_.find(job.videoId);
		if (it != cache_.end() && it->second.state == ShortCommentsState::More)
		{
			for (auto& c : page.items)
			{
				if (it->second.comments.size() >= MAX_COMMENTS) break;
				if (it->second.seen.insert(c.id).second) it->second.comments.push_back(std::move(c));
			}
			if (it->second.comments.size() >= MAX_COMMENTS) it->second.nextToken.clear();
			else it->second.nextToken = page.nextToken;
			it->second.state = ShortCommentsState::Ready;
			it->second.error.clear();
			version_.fetch_add(1);
			btLog("shorts: comments %s more +%zu total=%zu more=%d in %lld ms", job.videoId.c_str(), page.items.size(),
			      it->second.comments.size(), it->second.nextToken.empty() ? 0 : 1, tDone - t0);
		}
	}
	return true;
}

void ShortsComments::worker()
{
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || job_.valid; });
			if (stop_) break;
			job = job_;
			job_.valid = false;
		}
		std::string err;
		httpCommentsJob(job, err);
	}
}
