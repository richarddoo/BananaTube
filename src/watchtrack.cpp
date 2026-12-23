// BananaTube Phase 6+ - watch-history reporting for the signed-in YouTube account.
// Protocol mirrors community TVHTML5 research (StreamTube/SmartTube-style): ask the TV player for
// playbackTracking URLs as the account, then GET stats/playback and stats/watchtime pings.
// Only https://*.youtube.com URLs are ever sent the Bearer token.
#include "watchtrack.h"
#include "auth.h"
#include "common.h"
#include "json_min.h"
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <random>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

// Auth TVHTML5 player requires a current signatureTimestamp + playbackContext, otherwise YouTube
// answers UNPLAYABLE "The page needs to be reloaded." without playbackTracking.
constexpr const char* TV7_VERSION = "7.20260707.07.00";
constexpr const char* TV7_UA =
	"Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";
constexpr const char* HOMEPAGE_UA =
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";
constexpr size_t MAX_RESP = 4 * 1024 * 1024;

double nowSec()
{
	return btNowMs() / 1000.0;
}

std::string f3(double x)
{
	char b[48];
	snprintf(b, sizeof b, "%.3f", x);
	return b;
}

std::string jsonEscape(const std::string& s)
{
	std::string o;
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

std::string urlEncode(const std::string& s)
{
	static const char* hex = "0123456789ABCDEF";
	std::string o;
	for (unsigned char c : s)
	{
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
			o += (char)c;
		else
		{
			o += '%';
			o += hex[c >> 4];
			o += hex[c & 15];
		}
	}
	return o;
}

std::string randomCpn()
{
	static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	unsigned char b[16];
	bool ok = false;
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd >= 0)
	{
		ssize_t n = read(fd, b, sizeof b);
		close(fd);
		ok = n == (ssize_t)sizeof b;
	}
	if (!ok)
	{
		std::random_device rd;
		for (auto& x : b) x = (unsigned char)(rd() & 0xFF);
	}
	std::string out;
	for (unsigned char x : b) out += chars[x & 63];
	return out;
}

std::string wwwStatsUrl(const std::string& url)
{
	const std::string sPrefix = "https://s.youtube.com/";
	if (url.compare(0, sPrefix.size(), sPrefix) == 0) return "https://www.youtube.com/" + url.substr(sPrefix.size());
	return url;
}

bool isYouTubeHttpsUrl(const std::string& url)
{
	if (url.size() > 4096 || url.compare(0, 8, "https://") != 0) return false;
	for (unsigned char c : url)
		if (c <= 32 || c >= 127 || c == '\\') return false;
	std::string rest = url.substr(8);
	size_t slash = rest.find_first_of("/?#");
	std::string host = slash == std::string::npos ? rest : rest.substr(0, slash);
	if (host.empty() || host.size() > 253) return false;
	for (unsigned char c : host)
		if (!(std::isalnum(c) || c == '.' || c == '-')) return false;
	for (char& c : host) c = (char)std::tolower((unsigned char)c);
	if (host == "youtube.com") return true;
	const std::string suffix = ".youtube.com";
	return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool urlHasQueryParam(const std::string& url, const std::string& name)
{
	size_t q = url.find('?');
	if (q == std::string::npos) return false;
	size_t p = q + 1;
	while (p < url.size())
	{
		size_t amp = url.find('&', p);
		size_t end = amp == std::string::npos ? url.size() : amp;
		size_t eq = url.find('=', p);
		if (eq != std::string::npos && eq < end && eq - p == name.size() && url.compare(p, name.size(), name) == 0)
			return eq + 1 < end;
		if (amp == std::string::npos) break;
		p = amp + 1;
	}
	return false;
}

struct WriteCtx
{
	std::string data;
	size_t cap = MAX_RESP;
	bool overflow = false;
};

size_t writeCb(char* p, size_t s, size_t n, void* ud)
{
	auto* w = (WriteCtx*)ud;
	size_t len = s * n;
	if (w->data.size() + len > w->cap) { w->overflow = true; return 0; }
	w->data.append(p, len);
	return len;
}

long long fetchSignatureTimestamp()
{
	static std::mutex sm;
	static long long cached = 0;
	static long long fetchedAt = 0;
	std::lock_guard<std::mutex> lk(sm);
	long long now = btNowMs();
	if (cached > 0 && now - fetchedAt < 3600 * 1000LL) return cached;
	CURL* c = curl_easy_init();
	if (!c) return 0;
	WriteCtx wc;
	wc.cap = 2 * 1024 * 1024;
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, "Accept-Language: en-US,en;q=0.9");
	curl_easy_setopt(c, CURLOPT_URL, "https://www.youtube.com/");
	curl_easy_setopt(c, CURLOPT_USERAGENT, HOMEPAGE_UA);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &wc);
	CURLcode rc = curl_easy_perform(c);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (rc != CURLE_OK || wc.data.empty())
	{
		btLog("watch: could not fetch signatureTimestamp (homepage request failed)");
		return 0;
	}
	const std::string& html = wc.data;
	long long found = 0;
	const std::string key = "\"STS\"";
	size_t pos = 0;
	while ((pos = html.find(key, pos)) != std::string::npos)
	{
		size_t i = pos + key.size();
		while (i < html.size() && (html[i] == ' ' || html[i] == '\t' || html[i] == '\r' || html[i] == '\n')) i++;
		if (i < html.size() && html[i] == ':')
		{
			i++;
			while (i < html.size() && (html[i] == ' ' || html[i] == '\t' || html[i] == '\r' || html[i] == '\n')) i++;
			size_t start = i;
			while (i < html.size() && html[i] >= '0' && html[i] <= '9') i++;
			if (i > start)
			{
				found = atoll(html.substr(start, i - start).c_str());
				break;
			}
		}
		pos += key.size();
	}
	if (found <= 0)
	{
		btLog("watch: signatureTimestamp not found on homepage");
		return 0;
	}
	cached = found;
	fetchedAt = now;
	btLog("watch: loaded signatureTimestamp from homepage");
	return cached;
}


std::string statsUrl(const std::string& base, const std::vector<std::pair<std::string, std::string>>& fields)
{
	std::string path = base, query;
	size_t q = base.find('?');
	if (q != std::string::npos)
	{
		path = base.substr(0, q);
		query = base.substr(q + 1);
	}
	size_t hash = path.find('#');
	if (hash != std::string::npos) path = path.substr(0, hash);
	std::vector<std::pair<std::string, std::string>> params;
	size_t p = 0;
	while (p < query.size())
	{
		size_t amp = query.find('&', p);
		std::string kv = query.substr(p, amp == std::string::npos ? std::string::npos : amp - p);
		if (!kv.empty())
		{
			size_t eq = kv.find('=');
			if (eq == std::string::npos) params.push_back({kv, ""});
			else params.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
		}
		if (amp == std::string::npos) break;
		p = amp + 1;
	}
	for (const auto& f : fields)
	{
		bool replaced = false;
		for (auto& kv : params)
		{
			if (kv.first == f.first) { kv.second = urlEncode(f.second); replaced = true; break; }
		}
		if (!replaced) params.push_back({f.first, urlEncode(f.second)});
	}
	std::string out = path;
	if (!params.empty())
	{
		out += '?';
		for (size_t i = 0; i < params.size(); i++)
		{
			if (i) out += '&';
			out += params[i].first;
			out += '=';
			out += params[i].second;
		}
	}
	return out;
}

} // namespace

WatchTrackService::WatchTrackService()
{
	worker_ = std::thread(&WatchTrackService::workerLoop, this);
}

WatchTrackService::~WatchTrackService()
{
	shutdown();
}

void WatchTrackService::init(GoogleAuthService* auth)
{
	auth_ = auth;
}

void WatchTrackService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
}

void WatchTrackService::enqueue(const Job& j)
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		jobs_.push_back(j);
	}
	cv_.notify_one();
}

void WatchTrackService::begin(const std::string& videoId, double position, double length)
{
	if (!auth_ || !btValidVideoId(videoId) || !std::isfinite(position) || position < 0) return;
	if (active_) { active_ = false; }
	session_++;
	active_ = true;
	activeSession_ = session_;
	liveSession_.store(session_);
	startedAt_ = nowSec();
	lastReportAt_ = startedAt_;
	from_ = position;
	len_ = (std::isfinite(length) && length > 0) ? length : 0;
	pings_ = 0;
	playing_ = true;
	Job j;
	j.kind = Job::Begin;
	j.session = activeSession_;
	j.videoId = videoId;
	j.position = position;
	j.length = len_;
	enqueue(j);
	btLog("watch: history tracking queued for %s at %.1f s", videoId.c_str(), position);
}

void WatchTrackService::enqueueReport(double position, bool playing, bool last)
{
	if (!active_ && !last) return;
	if (!std::isfinite(position) || position < 0) return;
	double now = nowSec();
	Job j;
	j.kind = Job::Report;
	j.session = activeSession_;
	j.cmt = position;
	j.st = from_;
	j.rt = std::max(0.0, now - startedAt_);
	j.playing = playing;
	j.last = last;
	from_ = position;
	lastReportAt_ = now;
	pings_++;
	playing_ = playing;
	enqueue(j);
}

void WatchTrackService::progress(double position, bool playing)
{
	if (!active_ || !std::isfinite(position) || position < 0) return;
	double now = nowSec();
	double every = pings_ < 3 ? 10.0 : 40.0;
	if (playing != playing_ || (playing && now - lastReportAt_ >= every))
		enqueueReport(position, playing, false);
}

void WatchTrackService::seeked(double position)
{
	if (active_ && std::isfinite(position) && position >= 0) from_ = position;
}

void WatchTrackService::finish(double position)
{
	if (!active_) return;
	if (std::isfinite(position) && position >= 0) enqueueReport(position, false, true);
	active_ = false;
	btLog("watch: history session finished at %.1f s", std::isfinite(position) ? position : 0.0);
}

void WatchTrackService::cancel()
{
	if (!active_) return;
	active_ = false;
	liveSession_.store(0);
	uint64_t old = activeSession_;
	{
		std::lock_guard<std::mutex> g(m_);
		for (auto it = jobs_.begin(); it != jobs_.end();)
		{
			if (it->session == old) it = jobs_.erase(it);
			else ++it;
		}
	}
	btLog("watch: history tracking cancelled");
}

bool WatchTrackService::httpPostJson(const std::string& url, const std::string& body, const std::string& bearer,
                                     std::string& response, long& code, std::string& err)
{
	code = 0;
	response.clear();
	if (!isYouTubeHttpsUrl(url))
	{
		err = "refusing request to non-YouTube URL";
		return false;
	}
	CURL* c = curl_easy_init();
	if (!c) { err = "curl init"; return false; }
	WriteCtx wc;
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, "Content-Type: application/json");
	hs = curl_slist_append(hs, "Accept: application/json");
	hs = curl_slist_append(hs, "Origin: https://www.youtube.com");
	hs = curl_slist_append(hs, "X-YouTube-Client-Name: 7");
	hs = curl_slist_append(hs, (std::string("X-YouTube-Client-Version: ") + TV7_VERSION).c_str());
	if (!bearer.empty()) hs = curl_slist_append(hs, ("Authorization: Bearer " + bearer).c_str());
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, TV7_UA);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_POST, 1L);
	curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.data());
	curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)body.size());
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &wc);
	CURLcode rc = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (wc.overflow) { err = "response too large"; return false; }
	response = std::move(wc.data);
	return true;
}

int WatchTrackService::httpGet(const std::string& url, const std::string& bearer, const std::string& referer)
{
	if (!bearer.empty() && !isYouTubeHttpsUrl(url)) return -1;
	CURL* c = curl_easy_init();
	if (!c) return -1;
	WriteCtx wc;
	wc.cap = 16384;
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, ("Authorization: Bearer " + bearer).c_str());
	hs = curl_slist_append(hs, ("Referer: " + referer).c_str());
	hs = curl_slist_append(hs, "Origin: https://www.youtube.com");
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, TV7_UA);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 8L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &wc);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (rc != CURLE_OK) return -1;
	return (int)code;
}

bool WatchTrackService::fetchPlayerTracking(const std::string& token, const Job& job, Tracker& t)
{
	long long sts = fetchSignatureTimestamp();
	if (sts <= 0)
	{
		btLog("watch: no signatureTimestamp; playbackTracking unavailable");
		return false;
	}
	std::string body = std::string("{\"videoId\":\"") + jsonEscape(job.videoId) +
	                   "\",\"contentCheckOk\":true,\"racyCheckOk\":true,\"playbackContext\":{\"contentPlaybackContext\":{\"signatureTimestamp\":" +
	                   std::to_string(sts) + ",\"html5Preference\":\"HTML5_PREF_WANTS\"}},\"context\":{\"client\":{" +
	                   "\"clientName\":\"TVHTML5\",\"clientVersion\":\"" + TV7_VERSION + "\"," +
	                   "\"deviceMake\":\"Samsung\",\"deviceModel\":\"UKS9800\",\"osName\":\"Tizen\",\"osVersion\":\"2.4.0\"," +
	                   "\"userAgent\":\"" + jsonEscape(TV7_UA) + "\",\"hl\":\"en\",\"gl\":\"US\"}}}";
	std::string resp, err;
	long code = 0;
	if (!httpPostJson("https://www.youtube.com/youtubei/v1/player?prettyPrint=false", body, token, resp, code, err))
	{
		btLog("watch: player tracking request failed: %s", err.c_str());
		return false;
	}
	if (code != 200)
	{
		btLog("watch: player tracking request answered HTTP %ld", code);
		return false;
	}
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr) || root.type != JsonValue::Object)
	{
		btLog("watch: player tracking response invalid (%s)", perr.c_str());
		return false;
	}
	const JsonValue* pt = root.get("playbackTracking");
	if (!pt || pt->type != JsonValue::Object)
	{
		btLog("watch: player response had no playbackTracking");
		return false;
	}
	auto baseUrl = [&](const char* key) -> std::string {
		const JsonValue* o = pt->get(key);
		if (!o || o->type != JsonValue::Object) return "";
		const std::string* u = o->getStr("baseUrl");
		return u ? *u : "";
	};
	std::string rawPlayback = baseUrl("videostatsPlaybackUrl");
	std::string rawWatchtime = baseUrl("videostatsWatchtimeUrl");
	std::string playback = wwwStatsUrl(rawPlayback);
	std::string watchtime = wwwStatsUrl(rawWatchtime);
	if (!isYouTubeHttpsUrl(playback) || !isYouTubeHttpsUrl(watchtime))
	{
		btLog("watch: playbackTracking URLs missing or not youtube.com; skipping reports");
		return false;
	}
	if (!urlHasQueryParam(watchtime, "ei") || !urlHasQueryParam(watchtime, "vm") || !urlHasQueryParam(watchtime, "of"))
	{
		btLog("watch: playbackTracking URL missing ei/vm/of session params; skipping reports");
		return false;
	}
	t = Tracker{};
	t.valid = true;
	t.videoId = job.videoId;
	t.playbackUrl = playback;
	t.watchtimeUrl = watchtime;
	t.cpn = randomCpn();
	t.len = job.length;
	if (const JsonValue* vd = root.get("videoDetails"))
	{
		const JsonValue* ls = vd->get("lengthSeconds");
		double d = 0;
		if (ls && ls->type == JsonValue::Number) d = ls->num;
		else if (ls && ls->type == JsonValue::String) d = atof(ls->str.c_str());
		if (d > 0 && std::isfinite(d)) t.len = d;
	}
	return true;
}

void WatchTrackService::sendPing(const std::string& token, const Tracker& t, const std::string& base, double rt,
                                 const std::string& extraFields, const std::string& state)
{
	std::vector<std::pair<std::string, std::string>> fields;
	auto add = [&](const std::string& k, const std::string& v) { fields.push_back({k, v}); };
	add("ver", "2");
	add("cpn", t.cpn);
	add("c", "TVHTML5");
	add("cver", TV7_VERSION);
	add("cplayer", "UNIPLAYER");
	add("cplatform", "TV");
	add("cos", "Tizen");
	add("cosver", "2.4.0");
	add("fs", "0");
	add("volume", "100");
	add("muted", "0");
	add("lact", "1200");
	add("len", f3(t.len));
	add("rt", f3(rt));
	// extraFields is already URL-encoded key=value&... pairs generated by caller.
	size_t p = 0;
	while (p < extraFields.size())
	{
		size_t amp = extraFields.find('&', p);
		std::string kv = extraFields.substr(p, amp == std::string::npos ? std::string::npos : amp - p);
		if (!kv.empty())
		{
			size_t eq = kv.find('=');
			if (eq == std::string::npos) fields.push_back({kv, ""});
			else fields.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
		}
		if (amp == std::string::npos) break;
		p = amp + 1;
	}
	(void)state;
	std::string url = statsUrl(base, fields);
	std::string referer = "https://www.youtube.com/watch?v=" + t.videoId;
	int code = httpGet(url, token, referer);
	if (code < 200 || code >= 300 || code == -1) code = httpGet(url, token, referer);
	if (code < 200 || code >= 300) btLog("watch: stats ping failed (HTTP %d)", code);
}

void WatchTrackService::processBegin(const Job& job)
{
	if (!auth_) return;
	std::string token = auth_->accessToken();
	if (token.empty()) { btLog("watch: history report skipped (not signed in)"); return; }
	if (liveSession_.load() != job.session) return;
	Tracker t;
	if (!fetchPlayerTracking(token, job, t))
	{
		btLog("watch: history reporting unavailable for %s", job.videoId.c_str());
		return;
	}
	if (liveSession_.load() != job.session) return;
	cur_ = t;
	curSession_ = job.session;
	std::string extra = "cmt=" + urlEncode(f3(job.position)) + "&rtn=0&state=playing";
	sendPing(token, cur_, cur_.playbackUrl, 0.0, extra, "playing");
	btLog("watch: history reporting started for %s at %.1f s", job.videoId.c_str(), job.position);
}

void WatchTrackService::processReport(const Job& job)
{
	if (!cur_.valid || curSession_ != job.session || !auth_) return;
	std::string token = auth_->accessToken();
	if (token.empty()) return;
	double cmt = job.cmt;
	double st = (cmt >= job.st && cmt - job.st < 120.0) ? job.st : cmt;
	double rtn = std::max(job.rt, 1.0);
	std::string extra = "cmt=" + urlEncode(f3(cmt)) + "&st=" + urlEncode(f3(st)) + "&et=" + urlEncode(f3(cmt)) +
	                    "&state=" + (job.playing ? "playing" : "paused") +
	                    "&rtn=" + urlEncode(f3(rtn)) + "&rti=" + urlEncode(f3(rtn)) + "&idpj=-1&ldpj=-1";
	if (job.last) extra += "&final=1";
	// Send with the same 2xx logging path; sendPing silently retries.
	int before = 0;
	(void)before;
	std::vector<std::pair<std::string, std::string>> fields;
	auto add = [&](const std::string& k, const std::string& v) { fields.push_back({k, v}); };
	add("ver", "2"); add("cpn", cur_.cpn); add("c", "TVHTML5"); add("cver", TV7_VERSION); add("cplayer", "UNIPLAYER");
	add("cplatform", "TV"); add("cos", "Tizen"); add("cosver", "2.4.0"); add("fs", "0"); add("volume", "100"); add("muted", "0");
	add("lact", "1200"); add("len", f3(cur_.len)); add("rt", f3(job.rt));
	add("cmt", f3(cmt)); add("st", f3(st)); add("et", f3(cmt)); add("state", job.playing ? "playing" : "paused");
	add("rtn", f3(rtn)); add("rti", f3(rtn)); add("idpj", "-1"); add("ldpj", "-1");
	if (job.last) add("final", "1");
	std::string url = statsUrl(cur_.watchtimeUrl, fields);
	std::string referer = "https://www.youtube.com/watch?v=" + cur_.videoId;
	int code = httpGet(url, token, referer);
	if (code < 200 || code >= 300 || code == -1) code = httpGet(url, token, referer);
	if (code < 200 || code >= 300)
		btLog("watch: watchtime report failed (HTTP %d)", code);
	else if (job.last)
		btLog("watch: final watch-history report sent for %s at %.1f s", cur_.videoId.c_str(), cmt);
}

void WatchTrackService::workerLoop()
{
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || !jobs_.empty(); });
			if (jobs_.empty() && stop_) break;
			job = jobs_.front();
			jobs_.pop_front();
		}
		if (job.kind == Job::Begin) processBegin(job);
		else processReport(job);
	}
}
