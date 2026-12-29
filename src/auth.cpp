// BananaTube Phase 6+ - opt-in Google account sign-in (OAuth 2.0 TV/limited-input device flow).
// Uses the public YouTube TV (TVHTML5) client identifiers used by open-source TV clients (SmartTube/ReVanced);
// BananaTube is not affiliated with Google/YouTube. No password is ever entered into the app.
// Refresh token is stored only on this device in account.conf (0600); access tokens stay in memory.
#include "auth.h"
#include "common.h"
#include "json_min.h"
#include <curl/curl.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <random>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

// TVHTML5 client used by YouTube's TV app (also used by SmartTube / ReVanced open-source clients).
constexpr const char* CLIENT_ID = "861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com";
constexpr const char* CLIENT_SECRET = "SboVhoG9s0rNafixCSGGKXAT";
constexpr const char* OAUTH_SCOPE = "https://www.googleapis.com/auth/youtube";
constexpr const char* DEVICE_CODE_URL = "https://www.youtube.com/o/oauth2/device/code?prettyPrint=false";
constexpr const char* TOKEN_URL = "https://www.youtube.com/o/oauth2/token?prettyPrint=false";
constexpr const char* REVOKE_URL = "https://oauth2.googleapis.com/revoke";
constexpr const char* ACCOUNTS_URL = "https://www.youtube.com/youtubei/v1/account/accounts_list";
constexpr const char* TV_UA = "Mozilla/5.0 (SMART-TV; Linux; Tizen 8.0) AppleWebKit/537.36 (KHTML, like Gecko) SamsungBrowser/7.0 Chrome/108.0.5359.1 TV Safari/537.36";
constexpr const char* TV_CLIENT_VERSION = "7.20260707.07.00";
constexpr size_t MAX_RESP = 1024 * 1024;

struct WriteCtx
{
	std::string data;
	bool overflow = false;
};

size_t writeCb(char* p, size_t s, size_t n, void* ud)
{
	auto* w = (WriteCtx*)ud;
	size_t len = s * n;
	if (w->data.size() + len > MAX_RESP) { w->overflow = true; return 0; }
	w->data.append(p, len);
	return len;
}

struct XferCtx
{
	uint64_t gen = 0;
	const std::atomic<uint64_t>* cancel = nullptr;
	bool cancellable = false;
};

int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* x = (XferCtx*)ud;
	return (x->cancellable && x->cancel && x->cancel->load() != x->gen) ? 1 : 0;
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

std::string randomUuid()
{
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
	b[6] = (unsigned char)((b[6] & 0x0F) | 0x40);
	b[8] = (unsigned char)((b[8] & 0x3F) | 0x80);
	char out[40];
	snprintf(out, sizeof out, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
	         b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	return out;
}

// Minimal JSON helpers for accounts_list response.
const JsonValue* findKey(const JsonValue& v, const char* key, int depth = 0)
{
	if (depth > 40) return nullptr;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* x = v.get(key)) return x;
		for (const auto& kv : v.obj)
			if (const JsonValue* r = findKey(kv.second, key, depth + 1)) return r;
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
			if (const JsonValue* r = findKey(x, key, depth + 1)) return r;
	}
	return nullptr;
}

std::string jtext(const JsonValue* v, int depth = 0)
{
	if (!v || depth > 8) return "";
	if (v->type == JsonValue::String) return v->str;
	if (v->type != JsonValue::Object) return "";
	if (const std::string* s = v->getStr("simpleText")) return *s;
	if (const std::string* s = v->getStr("content")) return *s;
	if (const JsonValue* runs = v->get("runs"))
	{
		if (runs->type == JsonValue::Array)
		{
			std::string o;
			for (const auto& r : runs->arr)
				if (const std::string* t = r.getStr("text")) o += *t;
			return o;
		}
	}
	for (const char* k : {"text", "title"})
		if (const JsonValue* x = v->get(k))
		{
			std::string r = jtext(x, depth + 1);
			if (!r.empty()) return r;
		}
	return "";
}

std::string cleanAccountName(std::string s)
{
	for (char& c : s) if ((unsigned char)c < 0x20 || c == '\t') c = ' ';
	btTrim(s);
	if (s.size() > 80) s.resize(80);
	return s;
}

} // namespace

GoogleAuthService::GoogleAuthService()
{
	worker_ = std::thread(&GoogleAuthService::workerLoop, this);
}

GoogleAuthService::~GoogleAuthService()
{
	shutdown();
}

void GoogleAuthService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
		hasSignIn_ = false;
		hasRevoke_ = false;
		cancelGen_.fetch_add(1);
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
}

std::string GoogleAuthService::accountFilePath(const std::string& stateDir)
{
	return stateDir + "/account.conf";
}

void GoogleAuthService::init(const std::string& stateDir)
{
	{
		std::lock_guard<std::mutex> g(m_);
		stateDir_ = stateDir;
	}
	loadAccountFile();
	version_.fetch_add(1);
}

void GoogleAuthService::loadAccountFile()
{
	if (stateDir_.empty()) return;
	std::string path = accountFilePath(stateDir_);
	struct stat st{};
	if (stat(path.c_str(), &st) == 0 && (st.st_mode & 077) != 0) chmod(path.c_str(), 0600);
	std::ifstream f(path);
	if (!f) return;
	std::string line, refresh, name;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "refresh_token") refresh = v;
		else if (k == "account_name") name = cleanAccountName(v);
	}
	if (refresh.empty()) return;
	{
		std::lock_guard<std::mutex> t(tokenM_);
		refreshToken_ = refresh;
		accessToken_.clear();
		accessExpiryMs_ = 0;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		accountName_ = name.empty() ? "Google account" : name;
		accountAvatarUrl_.clear();
		userCode_.clear();
		verificationUrl_.clear();
		error_.clear();
		signedIn_.store(true);
		status_.store(SignedIn);
		hasProfileRefresh_ = true;
		version_.fetch_add(1);
	}
	cv_.notify_one();
	btLog("auth: saved account loaded from %s", path.c_str());
}

void GoogleAuthService::saveAccountFile(const std::string& refresh, const std::string& name)
{
	if (stateDir_.empty() || refresh.empty()) return;
	std::string path = accountFilePath(stateDir_);
	std::string tmp = path + ".tmp";
	int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) { btLog("auth: could not write %s", path.c_str()); return; }
	fchmod(fd, 0600);
	std::string data = "# BananaTube opt-in account (local only; revoke at myaccount.google.com/security)\n";
	data += "refresh_token=" + refresh + "\n";
	std::string nm = cleanAccountName(name);
	data += "account_name=" + nm + "\n";
	size_t off = 0;
	bool ok = true;
	while (off < data.size())
	{
		ssize_t n = write(fd, data.data() + off, data.size() - off);
		if (n <= 0) { ok = false; break; }
		off += (size_t)n;
	}
	if (ok) fsync(fd);
	close(fd);
	if (!ok) { unlink(tmp.c_str()); btLog("auth: account file write failed"); return; }
	chmod(tmp.c_str(), 0600);
	rename(tmp.c_str(), path.c_str());
}

void GoogleAuthService::clearAccountFile()
{
	if (stateDir_.empty()) return;
	unlink(accountFilePath(stateDir_).c_str());
}

std::string GoogleAuthService::userCode() const
{
	std::lock_guard<std::mutex> g(m_);
	return userCode_;
}
std::string GoogleAuthService::verificationUrl() const
{
	std::lock_guard<std::mutex> g(m_);
	return verificationUrl_;
}
std::string GoogleAuthService::accountName() const
{
	std::lock_guard<std::mutex> g(m_);
	return accountName_;
}
std::string GoogleAuthService::accountAvatarUrl() const
{
	std::lock_guard<std::mutex> g(m_);
	return accountAvatarUrl_;
}
std::string GoogleAuthService::error() const
{
	std::lock_guard<std::mutex> g(m_);
	return error_;
}

void GoogleAuthService::setTrouble(Status st, const std::string& err)
{
	std::lock_guard<std::mutex> g(m_);
	status_.store(st);
	error_ = err;
	userCode_.clear();
	verificationUrl_.clear();
	version_.fetch_add(1);
}

void GoogleAuthService::startSignIn()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_ || signedIn_.load()) return;
		uint64_t gen = ++nextGen_;
		cancelGen_.store(gen);
		userCode_.clear();
		verificationUrl_.clear();
		error_.clear();
		accountName_.clear();
		accountAvatarUrl_.clear();
		hasProfileRefresh_ = false;
		networkTrouble_.store(false);
		job_ = Job{};
		job_.gen = gen;
		hasSignIn_ = true;
		status_.store(RequestingCode);
		version_.fetch_add(1);
	}
	cv_.notify_all();
	btLog("auth: sign-in requested");
}

void GoogleAuthService::cancelSignIn()
{
	std::lock_guard<std::mutex> g(m_);
	Status st = (Status)status_.load();
	if (st != RequestingCode && st != WaitingForUser && st != Exchanging) return;
	cancelGen_.fetch_add(1);
	hasSignIn_ = false;
	signedIn_.store(false);
	status_.store(SignedOut);
	userCode_.clear();
	verificationUrl_.clear();
	error_.clear();
	accountName_.clear();
	accountAvatarUrl_.clear();
	hasProfileRefresh_ = false;
	networkTrouble_.store(false);
	version_.fetch_add(1);
	btLog("auth: sign-in cancelled");
}

void GoogleAuthService::signOut()
{
	std::string oldRefresh;
	{
		std::lock_guard<std::mutex> t(tokenM_);
		oldRefresh = refreshToken_;
		refreshToken_.clear();
		accessToken_.clear();
		accessExpiryMs_ = 0;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		cancelGen_.fetch_add(1);
		hasSignIn_ = false;
		signedIn_.store(false);
		status_.store(SignedOut);
		error_.clear();
		userCode_.clear();
		verificationUrl_.clear();
		accountName_.clear();
		accountAvatarUrl_.clear();
		hasProfileRefresh_ = false;
		if (!oldRefresh.empty()) { revokeToken_ = oldRefresh; hasRevoke_ = true; }
		version_.fetch_add(1);
	}
	clearAccountFile();
	cv_.notify_all();
	btLog("auth: signed out (local account cleared%s)", oldRefresh.empty() ? "" : ", revoke requested");
}

void GoogleAuthService::sleepInterruptible(int ms, uint64_t gen)
{
	int left = ms;
	while (left > 0 && !isCancelled(gen))
	{
		int slice = std::min(250, left);
		usleep((useconds_t)slice * 1000);
		left -= slice;
	}
}

bool GoogleAuthService::httpPost(const std::string& url, const std::string& body, const std::string& contentType,
                                 const std::string& bearer, const std::string& ua, std::string& response, long& code,
                                 bool cancellable, uint64_t gen, std::string& err)
{
	code = 0;
	response.clear();
	CURL* c = curl_easy_init();
	if (!c) { err = "curl init failed"; return false; }
	WriteCtx wc;
	XferCtx xc{gen, &cancelGen_, cancellable};
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, ("Content-Type: " + contentType).c_str());
	hs = curl_slist_append(hs, "Accept: application/json");
	if (!bearer.empty()) hs = curl_slist_append(hs, ("Authorization: Bearer " + bearer).c_str());
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua.c_str());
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
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &xc);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &wc);
	CURLcode rc = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (cancellable && isCancelled(gen)) { err = "cancelled"; return false; }
	if (rc != CURLE_OK) { err = curl_easy_strerror(rc); return false; }
	if (wc.overflow) { err = "response too large"; return false; }
	response = std::move(wc.data);
	return true;
}

bool GoogleAuthService::startDeviceCode(Job& job, uint64_t gen, std::string& err)
{
	std::string body = std::string("{\"client_id\":\"") + CLIENT_ID + "\",\"scope\":\"" + OAUTH_SCOPE +
	                   "\",\"device_id\":\"" + randomUuid() + "\",\"device_model\":\"ytlr::\"}";
	std::string resp;
	long code = 0;
	if (!httpPost(DEVICE_CODE_URL, body, "application/json", "", TV_UA, resp, code, true, gen, err))
	{
		if (isCancelled(gen)) err = "cancelled";
		return false;
	}
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr) || root.type != JsonValue::Object)
	{
		err = "invalid device-code response (HTTP " + std::to_string(code) + ")";
		return false;
	}
	if (const std::string* e = root.getStr("error"))
	{
		err = "Google rejected the code request: " + *e;
		return false;
	}
	if (code != 200) { err = "Google device-code HTTP " + std::to_string(code); return false; }
	const std::string* dc = root.getStr("device_code");
	const std::string* uc = root.getStr("user_code");
	const std::string* vu = root.getStr("verification_url");
	if (!dc || !uc || !vu || dc->empty() || uc->empty() || vu->empty())
	{
		err = "device-code response missing fields";
		return false;
	}
	job.deviceCode = *dc;
	job.userCode = *uc;
	job.verificationUrl = *vu;
	job.interval = (int)std::max(5.0, std::min(60.0, root.getNum("interval", 5.0)));
	job.expiresIn = (int)std::max(60.0, std::min(3600.0, root.getNum("expires_in", 1800.0)));
	return true;
}

bool GoogleAuthService::pollForToken(Job& job, std::string& access, std::string& refresh, long long& expiresIn,
                                     std::string& err, bool& pending, bool& slowDown)
{
	pending = false;
	slowDown = false;
	std::string body = std::string("{\"client_id\":\"") + CLIENT_ID + "\",\"client_secret\":\"" + CLIENT_SECRET +
	                   "\",\"code\":\"" + jsonEscape(job.deviceCode) + "\",\"grant_type\":\"http://oauth.net/grant_type/device/1.0\"}";
	std::string resp;
	long code = 0;
	if (!httpPost(TOKEN_URL, body, "application/json", "", TV_UA, resp, code, true, job.gen, err))
	{
		if (isCancelled(job.gen)) return false;
		networkTrouble_.store(true);
		pending = true;
		err = "network: " + err;
		return false;
	}
	networkTrouble_.store(false);
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr) || root.type != JsonValue::Object)
	{
		if (code == 200) { pending = true; err = "waiting for approval"; }
		else err = "token endpoint HTTP " + std::to_string(code);
		return false;
	}
	if (const std::string* e = root.getStr("error"))
	{
		if (*e == "authorization_pending") { pending = true; err = "authorization pending"; return false; }
		if (*e == "slow_down") { pending = true; slowDown = true; err = "slow down requested"; return false; }
		if (*e == "access_denied") { err = "Access denied on Google"; return false; }
		if (*e == "expired_token") { err = "Sign-in code expired"; return false; }
		err = "Google OAuth error: " + *e;
		return false;
	}
	const std::string* at = root.getStr("access_token");
	if (at && !at->empty())
	{
		access = *at;
		if (const std::string* rt = root.getStr("refresh_token")) refresh = *rt;
		expiresIn = (long long)std::max(60.0, root.getNum("expires_in", 3600.0));
		return true;
	}
	if (code == 200) { pending = true; err = "waiting for approval"; }
	else err = "token endpoint HTTP " + std::to_string(code);
	return false;
}

void GoogleAuthService::fetchAccountName(const std::string& access, uint64_t gen)
{
	if (access.empty()) return;
	std::string body = std::string("{\"context\":{\"client\":{\"hl\":\"en\",\"gl\":\"US\",\"clientName\":\"TVHTML5\",\"clientVersion\":\"") +
	                   TV_CLIENT_VERSION + "\"}},\"accountReadMask\":{\"returnOwner\":true,\"returnBrandAccounts\":true,\"returnPersonaAccounts\":false}}";
	std::string resp, err;
	long code = 0;
	bool ok = httpPost(ACCOUNTS_URL, body, "application/json", access, TV_UA, resp, code, true, gen, err);
	if (isCancelled(gen)) return;
	if (!ok || code != 200)
	{
		btLog("auth: account name lookup unavailable (%s)", ok ? ("HTTP " + std::to_string(code)).c_str() : err.c_str());
		return;
	}
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr)) return;
	const JsonValue* item = findKey(root, "accountItem");
	if (!item) return;
	const JsonValue* nm = findKey(*item, "accountName");
	std::string name = cleanAccountName(jtext(nm));
	std::string avatar;
	if (const JsonValue* ph = findKey(*item, "accountPhoto"))
	{
		if (const JsonValue* thumbs = ph->get("thumbnails"); thumbs && thumbs->type == JsonValue::Array)
		{
			for (const auto& t : thumbs->arr)
				if (const std::string* u = t.getStr("url"))
					if (!u->empty()) avatar = *u;
		}
		if (avatar.empty())
			if (const std::string* u = ph->getStr("url")) avatar = *u;
	}
	if (name.empty() && avatar.empty()) return;
	{
		std::lock_guard<std::mutex> g(m_);
		if (!isCancelled(gen))
		{
			bool changed = false;
			if (!name.empty() && name != accountName_) { accountName_ = name; changed = true; }
			if (!avatar.empty() && avatar != accountAvatarUrl_) { accountAvatarUrl_ = avatar; changed = true; }
			if (changed) version_.fetch_add(1);
		}
	}
	btLog("auth: account profile loaded");
}

void GoogleAuthService::doSignIn(Job job)
{
	uint64_t gen = job.gen;
	std::string err;
	if (!startDeviceCode(job, gen, err))
	{
		if (!isCancelled(gen)) setTrouble(Failed, err.empty() ? "Could not request sign-in code" : err);
		return;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		if (isCancelled(gen)) return;
		userCode_ = job.userCode;
		verificationUrl_ = job.verificationUrl;
		error_.clear();
		status_.store(WaitingForUser);
		version_.fetch_add(1);
	}
	btLog("auth: device code issued (interval=%d s, expires=%d s)", job.interval, job.expiresIn);
	long long deadline = btNowMs() + (long long)job.expiresIn * 1000;
	int interval = std::max(5, job.interval);
	int netErrors = 0;
	while (!isCancelled(gen) && btNowMs() < deadline)
	{
		sleepInterruptible(interval * 1000, gen);
		if (isCancelled(gen)) return;
		{
			std::lock_guard<std::mutex> g(m_);
			if (isCancelled(gen)) return;
			status_.store(Exchanging);
			version_.fetch_add(1);
		}
		std::string access, refresh;
		long long expiresIn = 3600;
		bool pending = false, slow = false;
		if (pollForToken(job, access, refresh, expiresIn, err, pending, slow))
		{
			if (isCancelled(gen)) return;
			if (refresh.empty())
			{
				std::lock_guard<std::mutex> t(tokenM_);
				refresh = refreshToken_;
			}
			if (refresh.empty())
			{
				if (!isCancelled(gen)) setTrouble(Failed, "Google returned no refresh token");
				return;
			}
			fetchAccountName(access, gen);
			if (isCancelled(gen)) return;
			std::string name;
			{
				std::lock_guard<std::mutex> g(m_);
				if (accountName_.empty()) accountName_ = "Google account";
				name = accountName_;
			}
			{
				std::lock_guard<std::mutex> t(tokenM_);
				refreshToken_ = refresh;
				accessToken_ = access;
				accessExpiryMs_ = btNowMs() + (long long)std::max(60, (int)std::min(3600LL, expiresIn - 60)) * 1000;
			}
			signedIn_.store(true);
			{
				std::lock_guard<std::mutex> g(m_);
				if (isCancelled(gen)) return;
				status_.store(SignedIn);
				error_.clear();
				userCode_.clear();
				verificationUrl_.clear();
				version_.fetch_add(1);
			}
			saveAccountFile(refresh, name);
			btLog("auth: signed in (account.conf saved locally)");
			return;
		}
		if (isCancelled(gen)) return;
		if (!pending)
		{
			setTrouble(Failed, err.empty() ? "Sign-in failed" : err);
			return;
		}
		if (slow) interval += 5;
		if (++netErrors <= 2 || netErrors % 5 == 0) btLog("auth: waiting for approval (%s)", err.c_str());
		{
			std::lock_guard<std::mutex> g(m_);
			if (!isCancelled(gen))
			{
				status_.store(WaitingForUser);
				version_.fetch_add(1);
			}
		}
	}
	if (!isCancelled(gen)) setTrouble(Failed, "Sign-in code expired - try again");
}

void GoogleAuthService::revokeToken(const std::string& refresh)
{
	if (refresh.empty()) return;
	std::string body = "token=" + urlEncode(refresh);
	std::string resp, err;
	long code = 0;
	bool ok = httpPost(REVOKE_URL, body, "application/x-www-form-urlencoded", "", TV_UA, resp, code, false, 0, err);
	btLog("auth: token revocation %s", ok && code == 200 ? "succeeded" : "did not complete");
}

bool GoogleAuthService::refreshAccessLocked(std::string& err)
{
	if (refreshToken_.empty()) { err = "signed out"; return false; }
	std::string body = std::string("{\"client_id\":\"") + CLIENT_ID + "\",\"client_secret\":\"" + CLIENT_SECRET +
	                   "\",\"refresh_token\":\"" + jsonEscape(refreshToken_) + "\",\"grant_type\":\"refresh_token\"}";
	std::string resp;
	long code = 0;
	if (!httpPost(TOKEN_URL, body, "application/json", "", TV_UA, resp, code, false, 0, err))
	{
		long long now = btNowMs();
		if (now - lastRefreshFailLog_ > 60000)
		{
			lastRefreshFailLog_ = now;
			btLog("auth: access token refresh network error (%s)", err.c_str());
		}
		return false;
	}
	JsonValue root;
	std::string perr;
	if (!btParseJson(resp, root, perr) || root.type != JsonValue::Object)
	{
		err = "invalid token response (HTTP " + std::to_string(code) + ")";
		btLog("auth: access token refresh failed: %s", err.c_str());
		return false;
	}
	if (const std::string* at = root.getStr("access_token"))
	{
		if (!at->empty())
		{
			accessToken_ = *at;
			long long exp = (long long)std::max(60.0, root.getNum("expires_in", 3600.0));
			accessExpiryMs_ = btNowMs() + std::max(60LL, exp - 60) * 1000;
			if (const std::string* rt = root.getStr("refresh_token"))
				if (!rt->empty()) refreshToken_ = *rt;
			btLog("auth: access token refreshed");
			return true;
		}
	}
	const std::string* e = root.getStr("error");
	std::string es = e ? *e : ("HTTP " + std::to_string(code));
	bool invalid = (code == 400 || code == 401 || (e && (*e == "invalid_grant" || *e == "invalid_client" || *e == "unauthorized_client")));
	if (invalid)
	{
		refreshToken_.clear();
		accessToken_.clear();
		accessExpiryMs_ = 0;
		signedIn_.store(false);
		clearAccountFile();
		std::lock_guard<std::mutex> g(m_);
		status_.store(SignedOut);
		error_ = "Session expired - sign in again";
		userCode_.clear();
		verificationUrl_.clear();
		version_.fetch_add(1);
		btLog("auth: refresh token rejected (%s); local account cleared", es.c_str());
	}
	else
	{
		long long now = btNowMs();
		if (now - lastRefreshFailLog_ > 60000)
		{
			lastRefreshFailLog_ = now;
			btLog("auth: access token refresh failed: %s", es.c_str());
		}
	}
	err = es;
	return false;
}

std::string GoogleAuthService::accessToken()
{
	std::lock_guard<std::mutex> t(tokenM_);
	if (!signedIn_.load() || refreshToken_.empty()) return "";
	if (!accessToken_.empty() && btNowMs() + 60000 < accessExpiryMs_) return accessToken_;
	std::string err;
	if (refreshAccessLocked(err)) return accessToken_;
	return "";
}

void GoogleAuthService::workerLoop()
{
	for (;;)
	{
		Job job;
		std::string revoke;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || hasSignIn_ || hasRevoke_ || hasProfileRefresh_; });
			if (stop_) break;
			if (hasRevoke_)
			{
				revoke = revokeToken_;
				revokeToken_.clear();
				hasRevoke_ = false;
				lk.unlock();
				revokeToken(revoke);
				continue;
			}
			if (hasProfileRefresh_)
			{
				hasProfileRefresh_ = false;
				uint64_t gen = cancelGen_.load();
				lk.unlock();
				std::string access = accessToken();
				if (!access.empty()) fetchAccountName(access, gen);
				continue;
			}
			job = job_;
			hasSignIn_ = false;
		}
		doSignIn(job);
	}
}
