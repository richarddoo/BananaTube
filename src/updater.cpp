// BananaTube in-app updater (GitHub Releases). See updater.h.
#include "updater.h"
#include "common.h"
#include "json_min.h"
#include "sha256.h"
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr const char* kLatestUrl = "https://api.github.com/repos/richarddoo/BananaTube/releases/latest";
constexpr const char* kDownloadPrefix = "https://github.com/richarddoo/BananaTube/releases/download/";
constexpr size_t kMaxReleaseJson = 512 * 1024;
constexpr size_t kMaxShaFile = 4096;
constexpr long long kMaxZipBytes = 128LL * 1024 * 1024;

struct MemSink
{
	std::string data;
	size_t cap = kMaxReleaseJson;
	bool overflow = false;
};

size_t writeMem(char* p, size_t s, size_t n, void* ud)
{
	auto* m = (MemSink*)ud;
	size_t len = s * n;
	if (m->data.size() + len > m->cap) { m->overflow = true; return 0; }
	m->data.append(p, len);
	return len;
}

struct FileSink
{
	FILE* f = nullptr;
	long long got = 0;
	long long maxBytes = kMaxZipBytes;
	long long total = 0;
	std::atomic<int>* pct = nullptr;
	std::atomic<bool>* cancel = nullptr;
	bool overflow = false;
	bool writeFailed = false;
};

size_t writeFile(char* p, size_t s, size_t n, void* ud)
{
	auto* w = (FileSink*)ud;
	if (w->cancel && w->cancel->load()) return 0;
	size_t len = s * n;
	if (w->got + (long long)len > w->maxBytes) { w->overflow = true; return 0; }
	if (len && fwrite(p, 1, len, w->f) != len) { w->writeFailed = true; return 0; }
	w->got += (long long)len;
	if (w->pct && w->total > 0)
	{
		long long pc = w->got * 100 / w->total;
		if (pc > 100) pc = 100;
		w->pct->store((int)pc);
	}
	return len;
}

int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* cancel = (std::atomic<bool>*)ud;
	return cancel && cancel->load() ? 1 : 0;
}

bool startsWith(const std::string& s, const char* prefix)
{
	size_t n = strlen(prefix);
	return s.size() >= n && s.compare(0, n, prefix) == 0;
}

bool parseVersion(const std::string& in, int& a, int& b, int& c)
{
	size_t i = (!in.empty() && (in[0] == 'v' || in[0] == 'V')) ? 1 : 0;
	int vals[3] = {0, 0, 0};
	for (int k = 0; k < 3; k++)
	{
		if (i >= in.size() || !std::isdigit((unsigned char)in[i])) return false;
		int v = 0;
		while (i < in.size() && std::isdigit((unsigned char)in[i]))
		{
			v = v * 10 + (in[i] - '0');
			if (v > 100000) return false;
			i++;
		}
		vals[k] = v;
		if (k < 2)
		{
			if (i >= in.size() || in[i] != '.') return false;
			i++;
		}
	}
	if (i != in.size()) return false;
	a = vals[0]; b = vals[1]; c = vals[2];
	return true;
}

std::string parseShaText(const std::string& s)
{
	std::string hex;
	for (unsigned char c : s)
	{
		if (std::isxdigit(c)) hex += (char)std::tolower(c);
		else break;
		if (hex.size() == 64) break;
	}
	return hex.size() == 64 ? hex : "";
}

std::string cleanNotes(const std::string& in)
{
	std::string out;
	bool space = false;
	for (unsigned char c : in)
	{
		if (c == '\n' || c == '\r' || c == '\t' || c == ' ') { if (!out.empty()) space = true; continue; }
		if (c < 0x20) continue;
		if (c == '#' || c == '*' || c == '`') continue;
		if (space)
		{
			if (out.size() < 1600) out += ' ';
			space = false;
		}
		if (out.size() < 1600) out += (char)c;
	}
	while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
	while (!out.empty() && out.back() == ' ') out.pop_back();
	if (out.size() >= 1600) out += "...";
	return out;
}

bool parseRelease(const std::string& json, std::string& version, std::string& notes, std::string& zipUrl,
                  std::string& shaUrl, long long& zipSize)
{
	JsonValue root;
	std::string perr;
	if (!btParseJson(json, root, perr) || root.type != JsonValue::Object) return false;
	if (root.getBool("draft", false) || root.getBool("prerelease", false)) return false;
	const std::string* tag = root.getStr("tag_name");
	if (!tag || tag->empty()) return false;
	version = (*tag)[0] == 'v' || (*tag)[0] == 'V' ? tag->substr(1) : *tag;
	int a = 0, b = 0, c = 0;
	if (!parseVersion(version, a, b, c)) return false;
	const std::string zipName = "BananaTube-" + version + "-aarch64.zip";
	const std::string shaName = zipName + ".sha256";
	const JsonValue* assets = root.get("assets");
	if (!assets || assets->type != JsonValue::Array) return false;
	const std::string* body = root.getStr("body");
	if (body) notes = cleanNotes(*body);
	bool gotZip = false, gotSha = false;
	for (const auto& a : assets->arr)
	{
		if (a.type != JsonValue::Object) continue;
		const std::string* name = a.getStr("name");
		const std::string* url = a.getStr("browser_download_url");
		if (!name || !url || !startsWith(*url, kDownloadPrefix)) continue;
		if (*name == zipName)
		{
			zipUrl = *url;
			gotZip = true;
			if (a.type == JsonValue::Object)
			{
				const JsonValue* sz = a.get("size");
				if (sz && sz->type == JsonValue::Number) zipSize = (long long)sz->num;
			}
		}
		else if (*name == shaName)
		{
			shaUrl = *url;
			gotSha = true;
		}
	}
	if (!gotZip || !gotSha || zipSize <= 0 || zipSize > kMaxZipBytes) return false;
	return true;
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

bool writeTextFile(const std::string& path, const std::string& data)
{
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) return false;
	bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
	if (fflush(f) != 0) ok = false;
	fsync(fileno(f));
	fclose(f);
	return ok;
}

} // namespace

UpdateService::UpdateService() = default;

UpdateService::~UpdateService()
{
	shutdown();
}

int UpdateService::compareVersions(const std::string& a, const std::string& b)
{
	int a1 = 0, a2 = 0, a3 = 0, b1 = 0, b2 = 0, b3 = 0;
	if (!parseVersion(a, a1, a2, a3) || !parseVersion(b, b1, b2, b3)) return 0;
	if (a1 != b1) return a1 < b1 ? -1 : 1;
	if (a2 != b2) return a2 < b2 ? -1 : 1;
	if (a3 != b3) return a3 < b3 ? -1 : 1;
	return 0;
}

std::string UpdateService::availableVersion() const
{
	std::lock_guard<std::mutex> g(m_);
	return availableVersion_;
}

std::string UpdateService::notes() const
{
	std::lock_guard<std::mutex> g(m_);
	return notes_;
}

std::string UpdateService::message() const
{
	std::lock_guard<std::mutex> g(m_);
	return message_;
}

long long UpdateService::zipSize() const
{
	std::lock_guard<std::mutex> g(m_);
	return zipSize_;
}

void UpdateService::joinWorker()
{
	if (worker_.joinable()) worker_.join();
}

void UpdateService::init(const std::string& stateDir, const std::string& currentVersion)
{
	joinWorker();
	cancel_.store(false);
	{
		std::lock_guard<std::mutex> g(m_);
		stateDir_ = stateDir;
		currentVersion_ = currentVersion;
		availableVersion_.clear();
		notes_.clear();
		message_.clear();
		shaUrl_.clear();
		zipUrl_.clear();
		zipSize_ = 0;
	}
	progress_.store(-1);
	st_.store(State::Idle);
	if (stateDir_.empty()) return;
	const std::string udir = stateDir_ + "/update";
	unlink((udir + "/pending.zip.tmp").c_str());
	unlink((udir + "/pending.sha256.tmp").c_str());
	unlink((udir + "/pending.ver.tmp").c_str());
	// If an update was already staged but not applied by the launcher, offer it again.
	std::string pver;
	{
		FILE* f = fopen((udir + "/pending.ver").c_str(), "rb");
		if (f)
		{
			char b[64];
			size_t n = fread(b, 1, sizeof b - 1, f);
			fclose(f);
			b[n] = 0;
			pver = b;
			btTrim(pver);
		}
	}
	int va = 0, vb = 0, vc = 0;
	bool pendingOk = parseVersion(pver, va, vb, vc) && compareVersions(pver, currentVersion) > 0 &&
	                 access((udir + "/pending.zip").c_str(), R_OK) == 0 &&
	                 access((udir + "/pending.sha256").c_str(), R_OK) == 0;
	if (pendingOk)
	{
		std::lock_guard<std::mutex> g(m_);
		availableVersion_ = pver;
		notes_ = "Update downloaded and verified. Restart BananaTube to finish installing it.";
		st_.store(State::Ready);
		progress_.store(100);
	}
	bump();
}

void UpdateService::shutdown()
{
	cancel_.store(true);
	joinWorker();
}

void UpdateService::cancel()
{
	cancel_.store(true);
}

void UpdateService::setFailed(const std::string& msg)
{
	{
		std::lock_guard<std::mutex> g(m_);
		message_ = msg;
	}
	st_.store(State::Failed);
	progress_.store(-1);
	bump();
	btLog("update: %s", msg.c_str());
}

void UpdateService::cleanupStaging()
{
	const std::string udir = stateDir_ + "/update";
	unlink((udir + "/pending.zip.tmp").c_str());
	unlink((udir + "/pending.sha256.tmp").c_str());
	unlink((udir + "/pending.ver.tmp").c_str());
}

bool UpdateService::fetchSmall(const std::string& url, size_t cap, std::string& body, long& code)
{
	code = 0;
	body.clear();
	CURL* c = curl_easy_init();
	if (!c) return false;
	MemSink sink;
	sink.cap = cap;
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, "Accept: application/vnd.github+json");
	std::string ua = "BananaTube/" + currentVersion_;
	hs = curl_slist_append(hs, ("User-Agent: " + ua).c_str());
	hs = curl_slist_append(hs, "X-GitHub-Api-Version: 2022-11-28");
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua.c_str());
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &cancel_);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeMem);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	if (rc != CURLE_OK || sink.overflow) return false;
	body = std::move(sink.data);
	return true;
}

bool UpdateService::downloadZip(const std::string& url, const std::string& path, long long expectedSize, long& code,
                                bool& writeFailed)
{
	code = 0;
	writeFailed = false;
	CURL* c = curl_easy_init();
	if (!c) return false;
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) { curl_easy_cleanup(c); return false; }
	FileSink sink;
	sink.f = f;
	sink.maxBytes = kMaxZipBytes;
	sink.total = expectedSize;
	sink.pct = &progress_;
	sink.cancel = &cancel_;
	struct curl_slist* hs = nullptr;
	hs = curl_slist_append(hs, "Accept: application/octet-stream");
	std::string ua = "BananaTube/" + currentVersion_;
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hs);
	curl_easy_setopt(c, CURLOPT_USERAGENT, ua.c_str());
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 256L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &cancel_);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeFile);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	curl_slist_free_all(hs);
	bool fileOk = fflush(f) == 0 && !ferror(f);
	fsync(fileno(f));
	fclose(f);
	writeFailed = sink.writeFailed || !fileOk;
	if (rc != CURLE_OK || sink.overflow || !fileOk) return false;
	(void)expectedSize;
	return true;
}

void UpdateService::check()
{
	State s = st_.load();
	if (s == State::Checking || s == State::Downloading) return;
	if (s == State::Ready) return;
	if (stateDir_.empty()) return;
	joinWorker();
	cancel_.store(false);
	{
		std::lock_guard<std::mutex> g(m_);
		message_.clear();
	}
	progress_.store(-1);
	st_.store(State::Checking);
	bump();
	btLog("update: checking GitHub releases");
	worker_ = std::thread([this] {
		std::string body;
		long code = 0;
		bool ok = fetchSmall(kLatestUrl, kMaxReleaseJson, body, code);
		if (cancel_.load()) { st_.store(State::Idle); bump(); return; }
		if (!ok)
		{
			setFailed("Could not reach GitHub - check Wi-Fi and try again");
			return;
		}
		if (code == 404)
		{
			setFailed("No published releases found yet");
			return;
		}
		if (code != 200)
		{
			setFailed("GitHub returned HTTP " + std::to_string(code));
			return;
		}
		std::string ver, notes, zipUrl, shaUrl;
		long long zipSize = 0;
		if (!parseRelease(body, ver, notes, zipUrl, shaUrl, zipSize))
		{
			setFailed("Unexpected response from GitHub Releases");
			return;
		}
		int cmp = compareVersions(ver, currentVersion_);
		{
			std::lock_guard<std::mutex> g(m_);
			availableVersion_ = ver;
			notes_ = notes;
			zipUrl_ = zipUrl;
			shaUrl_ = shaUrl;
			zipSize_ = zipSize;
			message_.clear();
		}
		if (cmp > 0)
		{
			st_.store(State::Available);
			bump();
			btLog("update: v%s available (installed v%s, %lld bytes)", ver.c_str(), currentVersion_.c_str(), zipSize);
		}
		else
		{
			st_.store(State::UpToDate);
			bump();
			btLog("update: up to date (installed v%s, latest v%s)", currentVersion_.c_str(), ver.c_str());
		}
	});
}

void UpdateService::download()
{
	State s0 = st_.load();
	if (!(s0 == State::Available || (s0 == State::Failed && !availableVersion().empty()))) return;
	joinWorker();
	std::string ver, zipUrl, shaUrl;
	long long zipSize = 0;
	{
		std::lock_guard<std::mutex> g(m_);
		ver = availableVersion_;
		zipUrl = zipUrl_;
		shaUrl = shaUrl_;
		zipSize = zipSize_;
		message_.clear();
	}
	if (stateDir_.empty() || zipUrl.empty() || shaUrl.empty())
	{
		setFailed("No update is ready to download");
		return;
	}
	cancel_.store(false);
	progress_.store(0);
	st_.store(State::Downloading);
	bump();
	btLog("update: downloading v%s", ver.c_str());
	worker_ = std::thread([this, ver, zipUrl, shaUrl, zipSize] {
		const std::string udir = stateDir_ + "/update";
		mkdirP(udir);
		cleanupStaging();
		// Fetch the published checksum first (small text file).
		std::string shaBody;
		long code = 0;
		if (!fetchSmall(shaUrl, kMaxShaFile, shaBody, code))
		{
			if (cancel_.load()) { st_.store(State::Idle); bump(); return; }
			setFailed("Could not download the update checksum - check Wi-Fi");
			return;
		}
		if (code != 200)
		{
			setFailed("Update checksum file returned HTTP " + std::to_string(code));
			return;
		}
		std::string want = parseShaText(shaBody);
		if (want.empty())
		{
			setFailed("The update checksum file is invalid");
			return;
		}
		const std::string tmp = udir + "/pending.zip.tmp";
		const std::string zipPath = udir + "/pending.zip";
		// Start the progress bar at the old/partial state.
		progress_.store(0);
		long zcode = 0;
		bool writeFailed = false;
		if (!downloadZip(zipUrl, tmp, zipSize, zcode, writeFailed))
		{
			cleanupStaging();
			if (cancel_.load()) { st_.store(State::Idle); bump(); return; }
			setFailed(writeFailed ? "Could not save the update - check free space"
			                      : "Download failed - check Wi-Fi and try again");
			return;
		}
		if (zcode != 200)
		{
			cleanupStaging();
			setFailed("Update download returned HTTP " + std::to_string(zcode));
			return;
		}
		struct stat st{};
		if (stat(tmp.c_str(), &st) != 0 || st.st_size < 1024 || st.st_size > kMaxZipBytes)
		{
			cleanupStaging();
			setFailed("The downloaded update file is invalid");
			return;
		}
		std::string got = btSha256File(tmp);
		if (got.empty() || got != want)
		{
			cleanupStaging();
			setFailed("Update checksum mismatch - nothing was changed");
			return;
		}
		// Stage: checksum and version first, then atomically rename the verified zip into place as the final step.
		const std::string shaOut = udir + "/pending.sha256";
		const std::string verOut = udir + "/pending.ver";
		const std::string shaTmp = shaOut + ".tmp";
		const std::string verTmp = verOut + ".tmp";
		if (!writeTextFile(shaTmp, want + "  BananaTube-" + ver + "-aarch64.zip\n") ||
		    !writeTextFile(verTmp, ver + "\n") || rename(shaTmp.c_str(), shaOut.c_str()) != 0 ||
		    rename(verTmp.c_str(), verOut.c_str()) != 0 || rename(tmp.c_str(), zipPath.c_str()) != 0)
		{
			unlink(tmp.c_str());
			unlink(shaOut.c_str());
			unlink(verOut.c_str());
			cleanupStaging();
			setFailed("Could not prepare the update for installation");
			return;
		}
		progress_.store(100);
		st_.store(State::Ready);
		bump();
		{
			std::lock_guard<std::mutex> g(m_);
			notes_ = "Update v" + ver + " downloaded and verified. Restart BananaTube to finish installing it.";
			message_.clear();
		}
		btLog("update: v%s staged (%lld bytes, sha256 verified)", ver.c_str(), (long long)st.st_size);
	});
}
