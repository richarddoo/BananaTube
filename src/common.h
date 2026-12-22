// BananaTube Phase 3 PoC — shared helpers
// MIT License (BananaTube). Portions adapted from Banana Player (MIT, (c) 2026 tonywei92).
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static inline long long btNowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

__attribute__((format(printf, 1, 2)))
static inline void btLog(const char* fmt, ...)
{
	char buf[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	// Keep every log entry on one line even when a title/query/error contains newlines.
	for (char* p = buf; *p; p++)
		if (*p == '\n' || *p == '\r') *p = ' ';
	fprintf(stderr, "[bt] %s\n", buf);
	fflush(stderr);
}

static inline void btTrim(std::string& s)
{
	size_t a = 0, b = s.size();
	while (a < b && (unsigned char)s[a] <= ' ') a++;
	while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
	s = s.substr(a, b - a);
}

static inline std::string btBase64UrlEncode(const std::string& in)
{
	static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	std::string out;
	out.reserve((in.size() + 2) / 3 * 4);
	size_t i = 0;
	while (i + 3 <= in.size())
	{
		uint32_t v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) | (unsigned char)in[i + 2];
		out += tbl[(v >> 18) & 63];
		out += tbl[(v >> 12) & 63];
		out += tbl[(v >> 6) & 63];
		out += tbl[v & 63];
		i += 3;
	}
	size_t rem = in.size() - i;
	if (rem == 1)
	{
		uint32_t v = (unsigned char)in[i] << 16;
		out += tbl[(v >> 18) & 63];
		out += tbl[(v >> 12) & 63];
	}
	else if (rem == 2)
	{
		uint32_t v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
		out += tbl[(v >> 18) & 63];
		out += tbl[(v >> 12) & 63];
		out += tbl[(v >> 6) & 63];
	}
	return out;
}

static inline bool btBase64UrlDecode(const std::string& in, std::string& out)
{
	auto val = [](char c) -> int {
		if (c >= 'A' && c <= 'Z') return c - 'A';
		if (c >= 'a' && c <= 'z') return 26 + c - 'a';
		if (c >= '0' && c <= '9') return 52 + c - '0';
		if (c == '-') return 62;
		if (c == '_') return 63;
		return -1;
	};
	out.clear();
	out.reserve(in.size() * 3 / 4);
	uint32_t acc = 0;
	int bits = 0;
	for (char c : in)
	{
		int v = val(c);
		if (v < 0) return false;
		acc = (acc << 6) | (uint32_t)v;
		bits += 6;
		if (bits >= 8)
		{
			bits -= 8;
			out += (char)((acc >> bits) & 0xFF);
		}
	}
	return true;
}

// A YouTube video ID is exactly 11 characters from [A-Za-z0-9_-]. Validate every ID before using it in
// cache/log/header/URL/body sinks, especially values received from remote metadata.
static inline bool btValidVideoId(const std::string& id)
{
	if (id.size() != 11) return false;
	for (unsigned char c : id)
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	return true;
}

// Parse a user-entered YouTube URL (or bare 11-character video ID) and return a canonical watch URL.
static inline bool btNormalizeYouTubeUrl(const std::string& rawIn, std::string& canonical, std::string& videoId, std::string& err)
{
	std::string raw = rawIn;
	btTrim(raw);
	if (raw.empty()) { err = "Enter a YouTube URL or video ID"; return false; }
	auto validId = [](const std::string& id) { return btValidVideoId(id); };
	auto extractIdFromPathOrQuery = [&](const std::string& host, const std::string& rest, std::string& idOut) -> bool {
		std::string path = rest, query;
		size_t q = rest.find('?');
		if (q != std::string::npos) { path = rest.substr(0, q); query = rest.substr(q + 1); }
		// drop fragment
		size_t h = path.find('#'); if (h != std::string::npos) path = path.substr(0, h);
		if (host == "youtu.be" || host == "www.youtu.be")
		{
			while (!path.empty() && path[0] == '/') path.erase(0, 1);
			size_t slash = path.find('/');
			if (slash != std::string::npos) path = path.substr(0, slash);
			if (validId(path)) { idOut = path; return true; }
			return false;
		}
		// /watch?v=ID
		if (path == "/watch" || path == "/watch/")
		{
			size_t pos = 0;
			while (pos < query.size())
			{
				size_t amp = query.find('&', pos);
				std::string kv = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
				if (kv.compare(0, 2, "v=") == 0)
				{
					std::string id = kv.substr(2);
					size_t extra = id.find_first_of("&#");
					if (extra != std::string::npos) id = id.substr(0, extra);
					if (validId(id)) { idOut = id; return true; }
				}
				if (amp == std::string::npos) break;
				pos = amp + 1;
			}
			return false;
		}
		for (const char* prefix : {"/shorts/", "/embed/", "/live/", "/v/"})
		{
			size_t pl = strlen(prefix);
			if (path.compare(0, pl, prefix) == 0)
			{
				std::string id = path.substr(pl);
				size_t slash = id.find('/');
				if (slash != std::string::npos) id = id.substr(0, slash);
				if (validId(id)) { idOut = id; return true; }
				return false;
			}
		}
		return false;
	};

	if (validId(raw))
	{
		videoId = raw;
		canonical = "https://www.youtube.com/watch?v=" + videoId;
		return true;
	}
	std::string s = raw;
	std::string scheme;
	size_t sep = s.find("://");
	if (sep != std::string::npos)
	{
		scheme = s.substr(0, sep);
		for (char& c : scheme) c = (char)tolower((unsigned char)c);
		if (scheme != "http" && scheme != "https")
		{
			err = "Only YouTube https URLs are supported";
			return false;
		}
		s = s.substr(sep + 3);
	}
	else
	{
		// allow missing scheme on recognizable hosts
		std::string low = s;
		for (char& c : low) c = (char)tolower((unsigned char)c);
		if (low.compare(0, 11, "youtube.com") != 0 && low.compare(0, 15, "www.youtube.com") != 0 &&
		    low.compare(0, 13, "m.youtube.com") != 0 && low.compare(0, 19, "music.youtube.com") != 0 &&
		    low.compare(0, 8, "youtu.be") != 0 && low.compare(0, 12, "www.youtu.be") != 0)
		{
			if (validId(low))
			{
				videoId = low;
				canonical = "https://www.youtube.com/watch?v=" + videoId;
				return true;
			}
			err = "Not a valid YouTube URL or video ID";
			return false;
		}
	}
	size_t slash = s.find('/');
	std::string host = slash == std::string::npos ? s : s.substr(0, slash);
	std::string rest = slash == std::string::npos ? "" : s.substr(slash);
	// strip credentials/port
	size_t at = host.rfind('@'); if (at != std::string::npos) host = host.substr(at + 1);
	size_t colon = host.find(':'); if (colon != std::string::npos) host = host.substr(0, colon);
	for (char& c : host) c = (char)tolower((unsigned char)c);
	if (host != "youtube.com" && host != "www.youtube.com" && host != "m.youtube.com" &&
	    host != "music.youtube.com" && host != "youtu.be" && host != "www.youtu.be")
	{
		err = "Only YouTube URLs are supported";
		return false;
	}
	std::string id;
	if (!extractIdFromPathOrQuery(host, rest, id))
	{
		err = "No valid 11-character video ID found in URL";
		return false;
	}
	videoId = id;
	canonical = "https://www.youtube.com/watch?v=" + videoId;
	return true;
}
