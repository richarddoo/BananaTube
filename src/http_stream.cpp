// BananaTube Phase 3 PoC — HTTPS Range stream callback for libmpv (system libcurl).
#include "http_stream.h"
#include "common.h"
#include <curl/curl.h>
#include <mpv/client.h>
#include <mpv/stream_cb.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <unistd.h>

namespace {
constexpr int64_t FIRST_CHUNK = 64 * 1024; // small first Range request: gets audio/video started sooner
constexpr int64_t CHUNK = 256 * 1024;      // subsequent chunks: good throughput without large buffers
constexpr const char* SCHEME_PREFIX = "bthttps://";
const char* UA = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
bool debugOn()
{
	static int v = -1;
	if (v < 0) v = getenv("BT_DEBUG") ? 1 : 0;
	return v == 1;
}
}

struct HttpStreams::Stream
{
	HttpStreams* owner = nullptr;
	std::string url;
	std::string hdrRaw;
	CURL* curl = nullptr;
	struct curl_slist* headers = nullptr;
	std::atomic<bool> cancelled{false};
	int64_t pos = 0;
	std::vector<char> buf;
	size_t bufOff = 0;
	int64_t bufStart = -1;
	int64_t total = -1;
	long long contentLength = -1;
	bool eof = false;
};

static size_t writeCb(char* ptr, size_t size, size_t nmemb, void* ud)
{
	auto* s = (HttpStreams::Stream*)ud;
	if (s->cancelled.load(std::memory_order_relaxed)) return 0;
	size_t n = size * nmemb;
	if (s->buf.size() + n > (size_t)(CHUNK * 3))
	{
		btLog("http: response chunk too large (range ignored?) -> abort");
		return 0;
	}
	s->buf.insert(s->buf.end(), ptr, ptr + n);
	return n;
}

static bool headerHas(const char* line, size_t len, const char* name)
{
	size_t nl = strlen(name);
	if (len < nl) return false;
	for (size_t i = 0; i < nl; i++)
		if (tolower((unsigned char)line[i]) != tolower((unsigned char)name[i])) return false;
	return len == nl || line[nl] == ':';
}

static size_t headerCb(char* buffer, size_t size, size_t nitems, void* ud)
{
	auto* s = (HttpStreams::Stream*)ud;
	size_t len = size * nitems;
	while (len > 0 && (buffer[len - 1] == '\r' || buffer[len - 1] == '\n')) len--;
	if (len > 0 && s->hdrRaw.size() < 1400)
	{
		for (size_t i = 0; i < len && s->hdrRaw.size() < 1400; i++)
		{
			unsigned char c = (unsigned char)buffer[i];
			s->hdrRaw += (c >= 32 && c < 127) ? (char)c : ' ';
		}
		s->hdrRaw += " | ";
	}
	if (headerHas(buffer, len, "content-range"))
	{
		// e.g. "Content-Range: bytes 0-524287/123456789" or ".../*"
		const char* p = buffer + 14;
		const char* end = buffer + len;
		while (p < end && (*p == ' ' || *p == '\t')) p++;
		if (end - p > 5 && strncasecmp(p, "bytes", 5) == 0)
		{
			p += 5;
			while (p < end && (*p == ' ' || *p == '\t')) p++;
			const char* slash = (const char*)memchr(p, '/', (size_t)(end - p));
			if (slash && slash + 1 < end)
			{
				if (slash[1] >= '0' && slash[1] <= '9')
				{
					long long t = strtoll(slash + 1, nullptr, 10);
					if (t > 0) s->total = t;
				}
			}
		}
	}
	else if (headerHas(buffer, len, "content-length"))
	{
		const char* p = buffer + 15;
		const char* end = buffer + len;
		while (p < end && (*p == ' ' || *p == '\t')) p++;
		if (p < end && *p >= '0' && *p <= '9')
			s->contentLength = strtoll(p, nullptr, 10);
	}
	return size * nitems;
}

static int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* s = (HttpStreams::Stream*)ud;
	return s->cancelled.load(std::memory_order_relaxed) ? 1 : 0;
}

HttpStreams::HttpStreams()
{
	curl_global_init(CURL_GLOBAL_DEFAULT);
}

HttpStreams::~HttpStreams()
{
	curl_global_cleanup();
}

bool HttpStreams::attach(mpv_handle* mpv)
{
	return mpv_stream_cb_add_ro(mpv, "bthttps", this, &HttpStreams::openCb) >= 0;
}

std::string HttpStreams::wrap(const std::string& realUrl)
{
	return std::string(SCHEME_PREFIX) + btBase64UrlEncode(realUrl);
}

HttpStreams::ProbeResult HttpStreams::probeUrl(const std::string& url)
{
	long long clen = -1;
	size_t cp = url.find("clen=");
	if (cp != std::string::npos) clen = strtoll(url.c_str() + cp + 5, nullptr, 10);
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
	if (!c) return ProbeError;
	size_t got = 0;
	auto discard = +[](char*, size_t sz, size_t n, void* ud) -> size_t { *(size_t*)ud += sz * n; return sz * n; };
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, UA);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_RANGE, range);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, discard);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &got);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	if (rc != CURLE_OK)
	{
		if (debugOn()) btLog("probe: range=%s rc=%d (%s)", range, (int)rc, curl_easy_strerror(rc));
		return ProbeError;
	}
	if (code == 206 || code == 200 || code == 416) return ProbeOk;
	if (code == 401 || code == 403 || code == 410)
	{
		btLog("probe: range=%s HTTP %ld (restricted URL)", range, code);
		return ProbeDenied;
	}
	if (debugOn()) btLog("probe: range=%s HTTP %ld", range, code);
	return ProbeError;
}

void HttpStreams::setLastError(const std::string& e)
{
	std::lock_guard<std::mutex> g(errLock);
	lastError = e;
}

std::string HttpStreams::takeLastError()
{
	std::lock_guard<std::mutex> g(errLock);
	std::string e = lastError;
	lastError.clear();
	return e;
}

int HttpStreams::openCb(void* self, char* uri, mpv_stream_cb_info* info)
{
	auto* me = (HttpStreams*)self;
	std::string u = uri ? uri : "";
	if (u.compare(0, strlen(SCHEME_PREFIX), SCHEME_PREFIX) != 0)
	{
		me->setLastError("bad stream scheme");
		return MPV_ERROR_LOADING_FAILED;
	}
	std::string url;
	if (!btBase64UrlDecode(u.substr(strlen(SCHEME_PREFIX)), url) || url.compare(0, 8, "https://") != 0)
	{
		me->setLastError("bad encoded stream URL");
		return MPV_ERROR_LOADING_FAILED;
	}
	auto* s = new Stream;
	s->owner = me;
	s->url = url;
	s->curl = curl_easy_init();
	if (!s->curl)
	{
		delete s;
		me->setLastError("curl init failed");
		return MPV_ERROR_LOADING_FAILED;
	}
	s->headers = curl_slist_append(s->headers, "Accept-Encoding: identity");
	s->buf.reserve((size_t)CHUNK);
	info->cookie = s;
	info->read_fn = &HttpStreams::readCb;
	info->seek_fn = &HttpStreams::seekCb;
	info->size_fn = &HttpStreams::sizeCb;
	info->close_fn = &HttpStreams::closeCb;
	info->cancel_fn = &HttpStreams::cancelCb;
	if (debugOn()) btLog("http: open url_len=%zu", url.size());
	return 0;
}

bool HttpStreams::fetchChunk(Stream* s, int64_t offset)
{
	if (s->cancelled.load()) return false;
	const int64_t chunk = offset == 0 ? FIRST_CHUNK : CHUNK;
	char range[96];
	snprintf(range, sizeof range, "%lld-%lld", (long long)offset, (long long)(offset + chunk - 1));
	const int maxAttempts = 3;
	CURLcode rc = CURLE_OK;
	long code = 0;
	for (int attempt = 0; attempt < maxAttempts; attempt++)
	{
		s->buf.clear();
		s->bufOff = 0;
		s->bufStart = offset;
		s->contentLength = -1;
		s->hdrRaw.clear();
		curl_easy_reset(s->curl);
		curl_easy_setopt(s->curl, CURLOPT_URL, s->url.c_str());
		curl_easy_setopt(s->curl, CURLOPT_PROTOCOLS_STR, "https");
		curl_easy_setopt(s->curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
		curl_easy_setopt(s->curl, CURLOPT_SSL_VERIFYPEER, 1L);
		curl_easy_setopt(s->curl, CURLOPT_SSL_VERIFYHOST, 2L);
		curl_easy_setopt(s->curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(s->curl, CURLOPT_MAXREDIRS, 5L);
		curl_easy_setopt(s->curl, CURLOPT_CONNECTTIMEOUT, 10L);
		curl_easy_setopt(s->curl, CURLOPT_LOW_SPEED_LIMIT, 512L);
		curl_easy_setopt(s->curl, CURLOPT_LOW_SPEED_TIME, 20L);
		curl_easy_setopt(s->curl, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(s->curl, CURLOPT_TCP_KEEPALIVE, 1L);
		if (attempt > 0) curl_easy_setopt(s->curl, CURLOPT_FRESH_CONNECT, 1L);
		curl_easy_setopt(s->curl, CURLOPT_USERAGENT, UA);
		curl_easy_setopt(s->curl, CURLOPT_RANGE, range);
		curl_easy_setopt(s->curl, CURLOPT_HTTPHEADER, s->headers);
		curl_easy_setopt(s->curl, CURLOPT_WRITEFUNCTION, writeCb);
		curl_easy_setopt(s->curl, CURLOPT_WRITEDATA, s);
		curl_easy_setopt(s->curl, CURLOPT_HEADERFUNCTION, headerCb);
		curl_easy_setopt(s->curl, CURLOPT_HEADERDATA, s);
		curl_easy_setopt(s->curl, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(s->curl, CURLOPT_XFERINFOFUNCTION, xferCb);
		curl_easy_setopt(s->curl, CURLOPT_XFERINFODATA, s);

		rc = curl_easy_perform(s->curl);
		code = 0;
		curl_easy_getinfo(s->curl, CURLINFO_RESPONSE_CODE, &code);
		if (s->cancelled.load())
		{
			s->owner->setLastError("cancelled");
			return false;
		}
		bool retryable = false;
		if (rc == CURLE_OK)
		{
			if (code == 416)
			{
				s->eof = true;
				return true;
			}
			if (code == 206)
			{
				if (s->buf.empty()) { s->eof = true; return true; }
				// Content-Range's total is the only reliable file size; Content-Length on a 206 is
				// just this chunk's length and must not overwrite the unknown stream total.
				s->bufStart = offset;
				if (s->total > 0 && offset + (int64_t)s->buf.size() >= s->total) s->eof = false;
				if (debugOn())
					btLog("http: range=%s rc=%d code=%ld got=%zu total=%lld", range, (int)rc, code, s->buf.size(), (long long)s->total);
				return true;
			}
			if (code == 200 && offset == 0)
			{
				// Server ignored Range: use this chunk, but cap future behavior.
				if (s->buf.size() > (size_t)CHUNK)
				{
					s->owner->noteError("server ignored HTTP Range");
					btLog("http: range=%s got %zu bytes for HTTP 200 (server ignored Range)", range, s->buf.size());
					return false;
				}
				if (s->contentLength > 0) s->total = s->contentLength;
				s->bufStart = offset;
				if (debugOn())
					btLog("http: range=%s rc=0 code=200 got=%zu total=%lld", range, s->buf.size(), (long long)s->total);
				return !s->buf.empty() || !s->eof;
			}
			if (code == 403 || code == 410)
			{
				char snippet[161];
				size_t sn = std::min(s->buf.size(), sizeof snippet - 1);
				for (size_t i = 0; i < sn; i++)
				{
					unsigned char c = (unsigned char)s->buf[i];
					snippet[i] = (c >= 32 && c < 127) ? (char)c : ' ';
				}
				snippet[sn] = 0;
				if (attempt + 1 >= maxAttempts)
				{
					char msg[96];
					snprintf(msg, sizeof msg, "stream URL expired/denied (HTTP %ld)", code);
					s->owner->noteAuthError(msg);
					std::string uhost = "?", exp = "?";
					size_t hs = s->url.find("://");
					if (hs != std::string::npos) { size_t he = s->url.find('/', hs + 3); uhost = s->url.substr(hs + 3, he == std::string::npos ? std::string::npos : he - hs - 3); }
					size_t ep = s->url.find("expire=");
					if (ep != std::string::npos) { ep += 7; size_t ee = s->url.find('&', ep); exp = s->url.substr(ep, ee == std::string::npos ? std::string::npos : ee - ep); }
					btLog("http: range=%s HTTP %ld after %d attempts (body: %s) host=%s expire=%s t=%lld hdrs: %s", range, code, maxAttempts,
					      snippet, uhost.c_str(), exp.c_str(), (long long)time(nullptr), s->hdrRaw.c_str());
					return false;
				}
				btLog("http: range=%s HTTP %ld -> retry %d/%d (body: %s)", range, code, attempt + 1, maxAttempts, snippet);
				usleep((useconds_t)(250000 * (attempt + 1)));
				if (s->cancelled.load()) { s->owner->setLastError("cancelled"); return false; }
				continue;
			}
			retryable = (code == 429 || code >= 500 || code == 0);
			if (!retryable)
			{
				char msg[120];
				snprintf(msg, sizeof msg, "unexpected HTTP %ld for range %s", code, range);
				s->owner->noteError(msg);
				btLog("http: range=%s HTTP %ld (unexpected)", range, code);
				return false;
			}
		}
		else
		{
			retryable = true;
		}
		// Transient network/HTTP failure: weak Wi-Fi drops happen; retry the same 512 KiB Range a couple of times
		// before surfacing an error to mpv (which would otherwise log a corrupt/partial packet and may recover on
		// the next read anyway).
		btLog("http: range=%s attempt %d/%d failed rc=%d (%s) code=%ld%s", range, attempt + 1, maxAttempts, (int)rc,
		      curl_easy_strerror(rc), code, retryable ? " -> retry" : "");
		if (!retryable || attempt + 1 >= maxAttempts)
		{
			char msg[160];
			snprintf(msg, sizeof msg, "stream request failed: %s (HTTP %ld)", curl_easy_strerror(rc), code);
			s->owner->noteError(msg);
			return false;
		}
		usleep((useconds_t)(250000 * (attempt + 1)));
		if (s->cancelled.load())
		{
			s->owner->setLastError("cancelled");
			return false;
		}
	}
	return false;
}

int64_t HttpStreams::readCb(void* cookie, char* out, uint64_t nbytes)
{
	auto* s = (Stream*)cookie;
	if (s->cancelled.load()) return -1;
	uint64_t need = nbytes;
	int64_t got = 0;
	while (need > 0)
	{
		size_t avail = s->buf.size() - s->bufOff;
		if (avail == 0)
		{
			if (s->eof) break;
			if (!s->owner->fetchChunk(s, s->pos))
			{
				return got > 0 ? got : -1;
			}
			avail = s->buf.size() - s->bufOff;
			if (avail == 0) break;
		}
		size_t take = (size_t)std::min<uint64_t>(avail, need);
		memcpy(out + got, s->buf.data() + s->bufOff, take);
		s->bufOff += take;
		s->pos += (int64_t)take;
		got += (int64_t)take;
		need -= take;
	}
	return got;
}

int64_t HttpStreams::seekCb(void* cookie, int64_t offset)
{
	auto* s = (Stream*)cookie;
	if (s->cancelled.load()) return MPV_ERROR_GENERIC;
	if (offset < 0) return MPV_ERROR_GENERIC;
	if (offset != s->pos)
	{
		s->pos = offset;
		s->buf.clear();
		s->bufOff = 0;
		s->bufStart = -1;
		s->eof = false;
	}
	return offset;
}

int64_t HttpStreams::sizeCb(void* cookie)
{
	auto* s = (Stream*)cookie;
	return s->total > 0 ? s->total : MPV_ERROR_UNSUPPORTED;
}

void HttpStreams::closeCb(void* cookie)
{
	auto* s = (Stream*)cookie;
	if (debugOn()) btLog("http: close");
	if (s->curl) curl_easy_cleanup(s->curl);
	if (s->headers) curl_slist_free_all(s->headers);
	delete s;
}

void HttpStreams::cancelCb(void* cookie)
{
	auto* s = (Stream*)cookie;
	s->cancelled.store(true, std::memory_order_relaxed);
}
