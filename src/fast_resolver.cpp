// Native anonymous stream resolver for regular videos and current Shorts.
// Mirrors tools/extract_fast.py's visionOS / iOS producer path, but runs in one persistent
// worker thread so each start avoids spawning Python (~0.45 s on the A55) and reuses its
// HTTPS connection/DNS cache between requests.
#include "fast_resolver.h"
#include "common.h"
#include "json_min.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <curl/curl.h>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

constexpr size_t MAX_JSON = 4 * 1024 * 1024;
constexpr size_t MAX_HTML = 6 * 1024 * 1024;
constexpr size_t MAX_PROBE_BODY = 256 * 1024;
constexpr long long VISITOR_TTL_SEC = 12 * 3600;
constexpr int MAX_ATTEMPTS = 3;

constexpr const char* UA_WEB = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
constexpr const char* UA_VISIONOS = "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";
constexpr const char* UA_IOS_PRODUCER = "com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";

struct CancelCheck
{
	uint64_t jobId = 0;
	const std::atomic<uint64_t>* cancelId = nullptr;
	bool cancelled() const { return cancelId && cancelId->load(std::memory_order_relaxed) == jobId; }
};

bool ensureDir(const std::string& path)
{
	if (path.empty()) return false;
	struct stat st;
	if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
	if (mkdir(path.c_str(), 0700) == 0) return true;
	return errno == EEXIST;
}

CURL* threadCurl()
{
	// Reuse one curl easy handle per worker thread: keeps the live HTTP/2 connection and DNS
	// cache warm across resolves.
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

struct HttpSink
{
	std::string data;
	size_t limit = MAX_JSON;
	bool overflow = false;
	const CancelCheck* cancel = nullptr;
};

size_t httpWriteCb(char* ptr, size_t size, size_t nmemb, void* ud)
{
	auto* s = (HttpSink*)ud;
	size_t n = size * nmemb;
	if (s->cancel && s->cancel->cancelled()) return 0;
	if (s->data.size() + n > s->limit)
	{
		s->overflow = true;
		return 0;
	}
	s->data.append(ptr, n);
	return n;
}

int httpXferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* s = (HttpSink*)ud;
	return (s->cancel && s->cancel->cancelled()) ? 1 : 0;
}

bool httpRequest(const char* method, const std::string& url, const std::string& body,
                 const std::vector<std::string>& headers, const char* ua, std::string& out, std::string& err,
                 size_t limit, const CancelCheck& cancel, long timeoutSec = 10)
{
	out.clear();
	err.clear();
	if (url.compare(0, 8, "https://") != 0) { err = "non-https url"; return false; }
	CURL* c = threadCurl();
	if (!c) { err = "curl init failed"; return false; }
	struct curl_slist* sl = nullptr;
	for (const auto& h : headers) sl = curl_slist_append(sl, h.c_str());
	HttpSink sink;
	sink.limit = limit;
	sink.cancel = &cancel;
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_COOKIEFILE, ""); // in-memory cookie jar (matches urllib CookieJar)
	if (std::strcmp(method, "POST") == 0)
	{
		curl_easy_setopt(c, CURLOPT_POST, 1L);
		curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.data());
		curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)body.size());
	}
	else
	{
		curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
	}
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, sl);
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, timeoutSec);
	curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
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
	if (cancel.cancelled()) { err = "cancelled"; return false; }
	if (rc != CURLE_OK)
	{
		if (sink.overflow) { err = "response too large"; return false; }
		err = std::string("net: ") + curl_easy_strerror(rc);
		return false;
	}
	if (sink.overflow) { err = "response too large"; return false; }
	if (code != 200) { err = "http: " + std::to_string(code); return false; }
	out.swap(sink.data);
	return true;
}

bool transientError(const std::string& e)
{
	if (e.compare(0, 4, "net:") == 0) return true;
	if (e == "http: 408" || e == "http: 429" || e.compare(0, 7, "http: 5") == 0) return true;
	return false;
}

bool validVisitor(const std::string& v)
{
	if (v.size() < 20 || v.size() > 2000) return false;
	for (unsigned char c : v)
		if (c < 33 || c >= 127 || c == '\\' || c == '"') return false;
	return true;
}

std::string visitorPath(const std::string& stateDir)
{
	if (stateDir.empty()) return "";
	return stateDir + "/cache/yt_visitor.json";
}

bool readCachedVisitor(const std::string& stateDir, std::string& visitor)
{
	std::string path = visitorPath(stateDir);
	if (path.empty()) return false;
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	char buf[4096];
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	if (n == 0) return false;
	buf[n] = 0;
	JsonValue root;
	std::string perr;
	if (!btParseJson(std::string(buf, n), root, perr)) return false;
	const JsonValue* ts = root.get("ts");
	const std::string* v = root.getStr("visitor");
	if (!ts || ts->type != JsonValue::Number || !v) return false;
	double age = (double)time(nullptr) - ts->num;
	if (age < -300 || age >= (double)VISITOR_TTL_SEC) return false;
	if (!validVisitor(*v)) return false;
	visitor = *v;
	return true;
}

bool saveCachedVisitor(const std::string& stateDir, const std::string& visitor)
{
	if (stateDir.empty()) return false;
	if (!ensureDir(stateDir) || !ensureDir(stateDir + "/cache")) return false;
	std::string path = visitorPath(stateDir);
	std::string tmp = path + ".fasttmp";
	std::string data = "{\"ts\": " + std::to_string((long long)time(nullptr)) + ", \"visitor\": \"" + visitor + "\"}";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return false;
	bool ok = fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0;
	if (fclose(f) != 0) ok = false;
	if (!ok) { unlink(tmp.c_str()); return false; }
	if (rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
	return true;
}

bool loadVisitor(const std::string& stateDir, const std::string& videoId, const CancelCheck& cancel,
                 std::string& visitor, std::string& err, bool force)
{
	if (!force && readCachedVisitor(stateDir, visitor)) return true;
	std::vector<std::string> headers = {"Accept-Language: en-US,en;q=0.9"};
	std::string html;
	if (!httpRequest("GET", "https://www.youtube.com/watch?v=" + videoId, "", headers, UA_WEB, html, err, MAX_HTML,
	                 cancel, 8))
		return false;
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
	if (!validVisitor(visitor)) { err = "bad visitorData"; return false; }
	saveCachedVisitor(stateDir, visitor);
	err.clear();
	return true;
}

bool fetchPlayer(const std::string& videoId, const std::string& visitor, int kind, JsonValue& root,
                 std::string& err, const CancelCheck& cancel)
{
	std::string ctx, headersName, headersVersion;
	const char* ua = nullptr;
	if (kind == 1)
	{
		ctx = std::string("\"clientName\":\"IOS_PRODUCER\",\"clientVersion\":\"0.147.945\",\"deviceMake\":\"Apple\",") +
		      "\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\",\"hl\":\"en\",\"gl\":\"US\"," +
		      "\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0";
		headersName = "92";
		headersVersion = "0.147.945";
		ua = UA_IOS_PRODUCER;
	}
	else
	{
		ctx = std::string("\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"deviceMake\":\"Apple\",") +
		      "\"deviceModel\":\"RealityDevice17,1\",\"userAgent\":\"" + UA_VISIONOS +
		      "\",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\",\"hl\":\"en\",\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0";
		headersName = "101";
		headersVersion = "1.02";
		ua = UA_VISIONOS;
	}
	std::string body = std::string("{\"context\":{\"client\":{") + ctx +
	                   "}},\"videoId\":\"" + videoId +
	                   "\",\"contentCheckOk\":true,\"racyCheckOk\":true,\"playbackContext\":{\"contentPlaybackContext\":"
	                   "{\"html5Preference\":\"HTML5_PREF_WANTS\"}}}";
	std::vector<std::string> headers = {
		"Content-Type: application/json", "Accept: application/json", "Origin: https://www.youtube.com",
		"Referer: https://www.youtube.com/", "Accept-Language: en-US,en;q=0.9",
		"X-YouTube-Client-Name: " + headersName, "X-YouTube-Client-Version: " + headersVersion,
		"X-Goog-Visitor-Id: " + visitor,
	};
	std::string raw;
	long long t0 = btNowMs();
	if (!httpRequest("POST", "https://www.youtube.com/youtubei/v1/player?prettyPrint=false", body, headers, ua, raw,
	                 err, MAX_JSON, cancel, 10))
		return false;
	if (getenv("BT_DEBUG"))
		btLog("fast-native: player %s %lld ms bytes=%zu", kind == 1 ? "ios" : "visionos", btNowMs() - t0, raw.size());
	if (!btParseJson(raw, root, err)) { err = "bad json: " + err; return false; }
	if (cancel.cancelled()) { err = "cancelled"; return false; }
	return true;
}

double numField(const JsonValue* v, double def = 0)
{
	if (!v) return def;
	if (v->type == JsonValue::Number) return v->num;
	if (v->type == JsonValue::String) return std::atof(v->str.c_str());
	return def;
}

bool truthyField(const JsonValue* v)
{
	if (!v) return false;
	switch (v->type)
	{
	case JsonValue::Null: return false;
	case JsonValue::Bool: return v->b;
	case JsonValue::Number: return v->num != 0;
	case JsonValue::String: return !v->str.empty();
	case JsonValue::Array: return !v->arr.empty();
	case JsonValue::Object: return !v->obj.empty();
	}
	return false;
}

bool validMediaUrl(const std::string& u)
{
	if (u.size() <= 8 || u.size() > 4000 || u.compare(0, 8, "https://") != 0) return false;
	for (unsigned char c : u)
		if (c < 33 || c >= 127 || c == '\\') return false;
	return true;
}

struct Vfmt
{
	double area = 0, h = 0, fps = 0, br = 0;
	int vert = 0;
	std::string url;
	long long clen = -1;
};

struct Afmt
{
	int def = 0, orig = 0;
	double br = 0, sr = 0;
	std::string url;
	long long clen = -1;
};

struct PickedFormats
{
	long long vClen = -1, aClen = -1;
};

bool pickFormats(const JsonValue& root, const std::string& videoId, int quality, bool portrait, ResolvedMedia& media,
                 PickedFormats& pf, std::string& err)
{
	if (root.type != JsonValue::Object) { err = "player response not object"; return false; }
	const JsonValue* ps = root.get("playabilityStatus");
	const std::string* status = ps ? ps->getStr("status") : nullptr;
	if (!status || *status != "OK")
	{
		err = "playability " + (status ? *status : std::string("?"));
		return false;
	}
	const JsonValue* vd = root.get("videoDetails");
	if (!vd || vd->type != JsonValue::Object) { err = "no videoDetails"; return false; }
	const std::string* vid = vd->getStr("videoId");
	if (!vid || *vid != videoId) { err = "video id mismatch"; return false; }
	bool liveNow = false;
	if (const JsonValue* mf = root.get("microformat"))
		if (const JsonValue* pm = mf->get("playerMicroformatRenderer"))
			if (const JsonValue* lb = pm->get("liveBroadcastDetails"))
				liveNow = lb->getBool("isLiveNow", false);
	if (vd->getBool("isLive", false) || vd->getBool("isUpcoming", false) || liveNow)
	{
		err = "live";
		return false;
	}
	const JsonValue* sd = root.get("streamingData");
	const JsonValue* adaptive = (sd && sd->type == JsonValue::Object) ? sd->get("adaptiveFormats") : nullptr;
	if (!adaptive || adaptive->type != JsonValue::Array || adaptive->arr.empty())
	{
		err = "no adaptive formats";
		return false;
	}
	std::vector<Vfmt> vs;
	std::vector<Afmt> as;
	for (const auto& fv : adaptive->arr)
	{
		if (fv.type != JsonValue::Object) continue;
		const std::string* mt = fv.getStr("mimeType");
		if (!mt) continue;
		const std::string* u = fv.getStr("url");
		if (!u || !validMediaUrl(*u)) continue;
		if (truthyField(fv.get("signatureCipher")) || truthyField(fv.get("cipher"))) continue;
		double br = numField(fv.get("bitrate"), 0);
		if (br <= 0) br = numField(fv.get("averageBitrate"), 0);
		long long clen = (long long)numField(fv.get("contentLength"), -1);
		if (mt->compare(0, 9, "video/mp4") == 0 && mt->find("avc1") != std::string::npos)
		{
			double h = numField(fv.get("height"), 0), w = numField(fv.get("width"), 0);
			if (h <= 0 || w <= 0) continue;
			Vfmt c;
			c.area = w * h;
			c.h = h;
			c.vert = h >= w ? 1 : 0;
			c.fps = numField(fv.get("fps"), 0);
			c.br = br;
			c.url = *u;
			c.clen = clen;
			vs.push_back(std::move(c));
		}
		else if (mt->compare(0, 9, "audio/mp4") == 0 && mt->find("mp4a") != std::string::npos)
		{
			Afmt c;
			const JsonValue* at = fv.get("audioTrack");
			c.def = (at && at->type == JsonValue::Object && at->getBool("audioIsDefault", false)) ? 1 : 0;
			c.orig = u->find("acont=dubbed") == std::string::npos ? 1 : 0;
			c.br = br;
			c.sr = numField(fv.get("sampleRate"), 0);
			c.url = *u;
			c.clen = clen;
			as.push_back(std::move(c));
		}
	}
	if (vs.empty() || as.empty()) { err = "no avc1/mp4a format"; return false; }
	int vpick = -1;
	if (!portrait)
	{
		double maxH = quality >= 720 ? 720 : (quality >= 480 ? 480 : 360);
		for (size_t i = 0; i < vs.size(); i++)
		{
			if (vs[i].h > maxH) continue;
			if (vpick < 0 || vs[i].h > vs[vpick].h ||
			    (vs[i].h == vs[vpick].h && (vs[i].fps > vs[vpick].fps ||
			     (vs[i].fps == vs[vpick].fps && vs[i].br > vs[vpick].br))))
				vpick = (int)i;
		}
	}
	else
	{
		double maxH = quality >= 480 ? 854.0 : 640.0;
		double budget = quality >= 480 ? 450000.0 : 330000.0;
		std::vector<int> within, vertWithin, vertAll;
		for (size_t i = 0; i < vs.size(); i++)
		{
			if (vs[i].vert) vertAll.push_back((int)i);
			if (vs[i].h <= maxH && vs[i].area <= budget)
			{
				within.push_back((int)i);
				if (vs[i].vert) vertWithin.push_back((int)i);
			}
		}
		if (!within.empty())
		{
			const std::vector<int>& pool = vertWithin.empty() ? within : vertWithin;
			for (int i : pool)
			{
				if (vpick < 0 || vs[i].area > vs[vpick].area ||
				    (vs[i].area == vs[vpick].area && (vs[i].fps > vs[vpick].fps ||
				     (vs[i].fps == vs[vpick].fps && vs[i].br > vs[vpick].br))))
					vpick = i;
			}
		}
		else
		{
			const std::vector<int>& pool = vertAll;
			if (!pool.empty())
			{
				for (int i : pool)
				{
					if (vpick < 0 || vs[i].area < vs[vpick].area ||
					    (vs[i].area == vs[vpick].area && (vs[i].fps < vs[vpick].fps ||
					     (vs[i].fps == vs[vpick].fps && vs[i].br < vs[vpick].br))))
						vpick = i;
				}
			}
			else
			{
				for (size_t i = 0; i < vs.size(); i++)
				{
					if (vpick < 0 || vs[i].area < vs[vpick].area ||
					    (vs[i].area == vs[vpick].area && (vs[i].fps < vs[vpick].fps ||
					     (vs[i].fps == vs[vpick].fps && vs[i].br < vs[vpick].br))))
						vpick = (int)i;
				}
			}
		}
	}
	if (vpick < 0) { err = "no avc1/mp4a format"; return false; }
	int apick = 0;
	for (size_t i = 1; i < as.size(); i++)
	{
		const Afmt& a = as[i];
		const Afmt& b = as[apick];
		if (a.def != b.def) { if (a.def > b.def) apick = (int)i; }
		else if (a.orig != b.orig) { if (a.orig > b.orig) apick = (int)i; }
		else if (a.br != b.br) { if (a.br > b.br) apick = (int)i; }
		else if (a.sr > b.sr) apick = (int)i;
	}
	media = ResolvedMedia{};
	media.videoId = videoId;
	media.canonicalUrl = "https://www.youtube.com/watch?v=" + videoId;
	if (const std::string* t = vd->getStr("title")) media.title = *t;
	if (const std::string* a = vd->getStr("author")) media.uploader = *a;
	if (media.uploader.empty())
		if (const std::string* o = vd->getStr("ownerChannelName")) media.uploader = *o;
	media.duration = numField(vd->get("lengthSeconds"), 0);
	media.videoUrl = vs[vpick].url;
	media.audioUrl = as[apick].url;
	media.live = false;
	pf.vClen = vs[vpick].clen;
	pf.aClen = as[apick].clen;
	err.clear();
	return true;
}

enum class ProbeStatus { Ok, Denied, Error };

struct ProbeSink
{
	size_t got = 0;
	const CancelCheck* cancel = nullptr;
};

size_t probeWriteCb(char* /*ptr*/, size_t size, size_t nmemb, void* ud)
{
	auto* s = (ProbeSink*)ud;
	size_t n = size * nmemb;
	if (s->cancel && s->cancel->cancelled()) return 0;
	s->got += n;
	if (s->got > MAX_PROBE_BODY) return 0;
	return n;
}

int probeXferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* s = (ProbeSink*)ud;
	return (s->cancel && s->cancel->cancelled()) ? 1 : 0;
}

ProbeStatus probeUrl(const std::string& url, long long clen, const CancelCheck& cancel)
{
	if (!validMediaUrl(url)) return ProbeStatus::Error;
	long long off = 2 * 1024 * 1024;
	if (clen > 0)
	{
		if (clen > 1200000) off = std::min<long long>(off, clen - 65536);
		else off = 0;
	}
	if (off < 0) off = 0;
	char range[64];
	snprintf(range, sizeof range, "%lld-%lld", off, off + 2047);
	CURL* c = curl_easy_init();
	if (!c) return ProbeStatus::Error;
	ProbeSink sink;
	sink.cancel = &cancel;
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, UA_WEB);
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
	curl_easy_setopt(c, CURLOPT_RANGE, range);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, probeXferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &sink);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, probeWriteCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	if (cancel.cancelled()) return ProbeStatus::Error;
	if (code == 206 || code == 200 || code == 416) return ProbeStatus::Ok;
	if (code == 401 || code == 403 || code == 410) return ProbeStatus::Denied;
	if (rc != CURLE_OK && code == 0) return ProbeStatus::Error;
	return ProbeStatus::Error;
}

bool probePair(const std::string& vu, long long vclen, const std::string& au, long long aclen,
               const CancelCheck& cancel, bool& denied, bool& probed)
{
	denied = false;
	probed = true;
	if (cancel.cancelled()) return false;
	ProbeStatus vs = ProbeStatus::Error, as = ProbeStatus::Error;
	std::thread tv([&] { vs = probeUrl(vu, vclen, cancel); });
	std::thread ta([&] { as = probeUrl(au, aclen, cancel); });
	tv.join();
	ta.join();
	if (cancel.cancelled()) return false;
	denied = (vs == ProbeStatus::Denied || as == ProbeStatus::Denied);
	if (getenv("BT_DEBUG"))
		btLog("fast-native: probe %d/%d", (int)vs, (int)as);
	return !denied;
}

FastResolveOutcome resolveJob(const std::string& videoId, int quality, const std::string& stateDir, bool portrait,
                              bool skipProbe, const CancelCheck& cancel)
{
	FastResolveOutcome out;
	long long t0 = btNowMs();
	auto finish = [&]() {
		out.elapsedMs = btNowMs() - t0;
		return out;
	};
	if (!btValidVideoId(videoId))
	{
		out.error = "invalid video id";
		return finish();
	}
	std::string visitor, err;
	std::string lastErr = "unavailable";
	bool refreshedVisitor = false;
	for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++)
	{
		if (cancel.cancelled()) { out.cancelled = true; return finish(); }
		if (visitor.empty() && !loadVisitor(stateDir, videoId, cancel, visitor, err, false))
		{
			if (cancel.cancelled()) { out.cancelled = true; return finish(); }
			lastErr = err.empty() ? "fallback" : err;
			if (transientError(lastErr) && attempt + 1 < MAX_ATTEMPTS)
			{
				usleep(200000);
				continue;
			}
			out.error = lastErr;
			return finish();
		}
		JsonValue root;
		std::string perr;
		bool fetched = fetchPlayer(videoId, visitor, 0, root, perr, cancel);
		if (cancel.cancelled()) { out.cancelled = true; return finish(); }
		if (!fetched)
		{
			lastErr = perr;
			if (transientError(perr) && attempt + 1 < MAX_ATTEMPTS)
			{
				usleep(150000 * (attempt + 1));
				continue;
			}
			if (transientError(perr)) break;
			if (!refreshedVisitor && (perr == "http: 400" || perr == "http: 401" || perr == "http: 403"))
			{
				std::string v2;
				if (loadVisitor(stateDir, videoId, cancel, v2, err, true)) { visitor = v2; refreshedVisitor = true; continue; }
			}
			break;
		}
		const JsonValue* ps = root.get("playabilityStatus");
		const std::string* status = ps ? ps->getStr("status") : nullptr;
		bool usedAlt = false;
		if (!status || *status != "OK")
		{
			JsonValue alt;
			std::string aerr;
			bool altOk = fetchPlayer(videoId, visitor, 1, alt, aerr, cancel);
			if (cancel.cancelled()) { out.cancelled = true; return finish(); }
			const JsonValue* aps = altOk ? alt.get("playabilityStatus") : nullptr;
			const std::string* ast = aps ? aps->getStr("status") : nullptr;
			if (altOk && ast && *ast == "OK")
			{
				root = std::move(alt);
				usedAlt = true;
			}
			else
			{
				lastErr = "playability " + (status ? *status : std::string("?"));
				if (!refreshedVisitor)
				{
					std::string v2;
					if (loadVisitor(stateDir, videoId, cancel, v2, err, true)) { visitor = v2; refreshedVisitor = true; continue; }
				}
				break;
			}
		}
		ResolvedMedia media;
		PickedFormats pf;
		std::string berr;
		bool picked = pickFormats(root, videoId, quality, portrait, media, pf, berr);
		if (!picked && !usedAlt)
		{
			JsonValue alt;
			std::string aerr;
			if (fetchPlayer(videoId, visitor, 1, alt, aerr, cancel))
			{
				ResolvedMedia m2;
				PickedFormats pf2;
				std::string berr2;
				if (pickFormats(alt, videoId, quality, portrait, m2, pf2, berr2))
				{
					root = std::move(alt);
					media = std::move(m2);
					pf = pf2;
					usedAlt = true;
					picked = true;
				}
			}
			if (cancel.cancelled()) { out.cancelled = true; return finish(); }
		}
		if (!picked)
		{
			lastErr = berr;
			if (berr == "live" || berr == "video id mismatch") break;
			if (berr.compare(0, 10, "playability") == 0 && !refreshedVisitor)
			{
				std::string v2;
				if (loadVisitor(stateDir, videoId, cancel, v2, err, true)) { visitor = v2; refreshedVisitor = true; continue; }
			}
			continue;
		}
		bool probed = false;
		if (!skipProbe)
		{
			bool denied = false;
			if (!probePair(media.videoUrl, pf.vClen, media.audioUrl, pf.aClen, cancel, denied, probed))
			{
				if (cancel.cancelled()) { out.cancelled = true; return finish(); }
			}
			if (denied && !usedAlt)
			{
				JsonValue alt;
				std::string aerr;
				if (fetchPlayer(videoId, visitor, 1, alt, aerr, cancel))
				{
					ResolvedMedia m2;
					PickedFormats pf2;
					std::string berr2;
					if (pickFormats(alt, videoId, quality, portrait, m2, pf2, berr2))
					{
						bool d2 = false, p2 = false;
						probePair(m2.videoUrl, pf2.vClen, m2.audioUrl, pf2.aClen, cancel, d2, p2);
						if (!d2)
						{
							media = std::move(m2);
							pf = pf2;
							denied = false;
							probed = p2;
						}
					}
				}
				if (cancel.cancelled()) { out.cancelled = true; return finish(); }
			}
			if (denied)
			{
				lastErr = "restricted stream URLs";
				break;
			}
		}
		out.ok = true;
		out.media = std::move(media);
		out.probed = probed;
		out.error.clear();
		return finish();
	}
	out.error = lastErr;
	if (out.error.compare(0, 4, "net:") != 0 && out.error.compare(0, 5, "http:") != 0)
		out.error = "fallback: " + out.error;
	return finish();
}

// Single persistent worker so the thread-local CURL handle keeps its HTTP/2 connection/DNS cache.
struct Job
{
	uint64_t id = 0;
	std::string videoId, stateDir;
	int quality = 0;
	bool portrait = false, skipProbe = false;
};

struct Worker
{
	std::mutex m;
	std::condition_variable cv;
	bool started = false, stop = false, hasPending = false;
	std::thread thread;
	Job pending;
	uint64_t nextId = 1, currentId = 0, doneId = 0;
	std::atomic<uint64_t> cancelId{0};
	FastResolveOutcome done;

	void loop()
	{
		for (;;)
		{
			Job job;
			{
				std::unique_lock<std::mutex> lk(m);
				cv.wait(lk, [&] { return stop || hasPending; });
				if (stop && !hasPending) break;
				if (stop) break;
				job = pending;
				hasPending = false;
				currentId = job.id;
			}
			CancelCheck cancel{job.id, &cancelId};
			FastResolveOutcome res;
			if (cancel.cancelled())
			{
				res.cancelled = true;
				res.error = "cancelled";
			}
			else
			{
				res = resolveJob(job.videoId, job.quality, job.stateDir, job.portrait, job.skipProbe, cancel);
			}
			{
				std::lock_guard<std::mutex> lk(m);
				doneId = job.id;
				done = std::move(res);
				if (currentId == job.id) currentId = 0;
			}
		}
	}

	uint64_t submit(const Job& j)
	{
		std::lock_guard<std::mutex> lk(m);
		if (!started)
		{
			started = true;
			thread = std::thread([this] { loop(); });
		}
		Job p = j;
		p.id = nextId++;
		pending = p;
		hasPending = true;
		cv.notify_all();
		return p.id;
	}

	bool poll(uint64_t id, FastResolveOutcome& out)
	{
		std::lock_guard<std::mutex> lk(m);
		if (doneId != id) return false;
		out = std::move(done);
		doneId = 0;
		return true;
	}
};

Worker& worker()
{
	// Intentionally leaked: it owns the persistent worker thread joined in fastResolverShutdown().
	static Worker* w = new Worker();
	return *w;
}

} // namespace

uint64_t fastResolverSubmit(const std::string& videoId, int quality, const std::string& stateDir, bool portrait, bool skipProbe)
{
	if (!btValidVideoId(videoId)) return 0;
	Job j;
	j.videoId = videoId;
	j.quality = quality;
	j.stateDir = stateDir;
	j.portrait = portrait;
	j.skipProbe = skipProbe;
	return worker().submit(j);
}

void fastResolverCancel(uint64_t jobId)
{
	if (!jobId) return;
	Worker& w = worker();
	w.cancelId.store(jobId, std::memory_order_relaxed);
	w.cv.notify_all();
}

bool fastResolverPoll(uint64_t jobId, FastResolveOutcome& out)
{
	if (!jobId) return false;
	return worker().poll(jobId, out);
}

void fastResolverShutdown()
{
	Worker& w = worker();
	{
		std::lock_guard<std::mutex> lk(w.m);
		w.stop = true;
		w.hasPending = false;
		if (w.currentId) w.cancelId.store(w.currentId, std::memory_order_relaxed);
	}
	w.cv.notify_all();
	if (w.thread.joinable()) w.thread.join();
}
