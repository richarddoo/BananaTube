// BananaTube - offline video downloads.
// Resolves streams with Extractor (anonymous fast resolver + yt-dlp fallback), downloads the video and
// audio as separate local files in HTTPS Range chunks, and keeps a local metadata index. Bash-safe:
// all URLs must be https, files are written via .part temp files and renamed only after both streams finish.
#include "downloads.h"
#include "common.h"
#include "extractor.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <curl/curl.h>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr long long kMaxVideoBytes = 1024LL * 1024 * 1024; // 1 GiB
constexpr long long kMaxAudioBytes = 256LL * 1024 * 1024;  // 256 MiB
constexpr long long kMinFreeBefore = 300LL * 1024 * 1024;
constexpr long long kMinFreeDuring = 32LL * 1024 * 1024;
constexpr long long kChunkBytes = 1024 * 1024;

bool dlEnsureDir(const std::string& path)
{
	struct stat st;
	if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
	if (mkdir(path.c_str(), 0700) == 0) return true;
	return errno == EEXIST;
}

void dlEnsureParents(const std::string& path)
{
	std::string cur;
	for (size_t i = 0; i < path.size(); i++)
	{
		cur += path[i];
		if (path[i] == '/' && cur.size() > 1) dlEnsureDir(cur);
	}
	if (!path.empty()) dlEnsureDir(path);
}

bool dlHttps(const std::string& url)
{
	if (url.size() > 8192 || url.compare(0, 8, "https://") != 0) return false;
	for (unsigned char c : url)
		if (c == '\r' || c == '\n' || c < 0x20) return false;
	return true;
}

std::string dlSanitize(const std::string& s)
{
	std::string o;
	o.reserve(s.size());
	for (char c : s)
		if (c != '\t' && c != '\n' && c != '\r') o += c;
	return o;
}

std::string dlFormatDuration(double t)
{
	if (!std::isfinite(t) || t <= 0) return "";
	int s = (int)(t + 0.5);
	int h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
	char b[32];
	if (h > 0) snprintf(b, sizeof b, "%d:%02d:%02d", h, m, sec);
	else snprintf(b, sizeof b, "%d:%02d", m, sec);
	return b;
}

bool dlRetryableUrlError(const std::string& err)
{
	return err.find("HTTP 401") != std::string::npos || err.find("HTTP 403") != std::string::npos ||
	       err.find("HTTP 410") != std::string::npos || err.find("restricted") != std::string::npos ||
	       err.find("expired") != std::string::npos || err.find("416") != std::string::npos;
}

} // namespace

struct DownloadCurlCtx
{
	DownloadService* svc = nullptr;
	std::string id;
	uint64_t jobId = 0;
	FILE* f = nullptr;
	long long maxBytes = 0;
	long long chunkGot = 0;
	long long totalGot = 0;
	long long rangeTotal = -1;
	long long contentLength = -1;
	bool overflow = false;
	bool cancelled = false;
	bool writeError = false;

	static size_t writeCb(char* ptr, size_t size, size_t nmemb, void* ud)
	{
		auto* c = (DownloadCurlCtx*)ud;
		size_t n = size * nmemb;
		if (c->overflow || c->totalGot + (long long)n > c->maxBytes)
		{
			c->overflow = true;
			return 0;
		}
		if (n > 0 && fwrite(ptr, 1, n, c->f) != n)
		{
			c->writeError = true;
			return 0;
		}
		c->chunkGot += (long long)n;
		c->totalGot += (long long)n;
		return n;
	}

	static size_t headerCb(char* buffer, size_t size, size_t nitems, void* ud)
	{
		auto* c = (DownloadCurlCtx*)ud;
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
		auto* c = (DownloadCurlCtx*)ud;
		if (!c->svc->isCurrent(c->id, c->jobId))
		{
			c->cancelled = true;
			return 1;
		}
		return 0;
	}
};

DownloadService::~DownloadService()
{
	shutdown();
}

void DownloadService::init(const std::string& appRoot, const std::string& stateDir)
{
	if (inited_)
	{
		shutdown();
	}
	appRoot_ = appRoot;
	stateDir_ = stateDir;
	downloadsDir_ = stateDir_ + "/downloads";
	musicDir_ = downloadsDir_ + "/music";
	indexTemp_ = stateDir_ + "/downloads.tsv.tmp";
	dlEnsureParents(stateDir_);
	dlEnsureParents(downloadsDir_);
	dlEnsureParents(musicDir_);
	size_t saved = 0;
	{
		std::lock_guard<std::mutex> g(m_);
		items_.clear();
		queue_.clear();
		stop_ = false;
		loadIndexLocked();
		saved = items_.size();
		// Remove stale partial files from an interrupted run, leftover final files that are not in the
		// saved index, and an old temp index. Only exact app-managed names are touched.
		if (DIR* d = opendir(downloadsDir_.c_str()))
		{
			while (dirent* e = readdir(d))
			{
				std::string n = e->d_name;
				if (n.size() > 5 && n.compare(n.size() - 5, 5, ".part") == 0)
				{
					unlink((downloadsDir_ + "/" + n).c_str());
					continue;
				}
				bool vfile = n.size() == 17 && n.compare(11, 6, ".v.mp4") == 0;
				bool afile = n.size() == 17 && n.compare(11, 6, ".a.m4a") == 0;
				if (!vfile && !afile) continue;
				std::string id = n.substr(0, 11);
				if (!btValidVideoId(id)) continue;
				bool known = false;
				for (const auto& it : items_)
					if (it.videoId == id && it.kind == DownloadKind::Video) { known = true; break; }
				if (!known) unlink((downloadsDir_ + "/" + n).c_str());
			}
			closedir(d);
		}
		if (DIR* md = opendir(musicDir_.c_str()))
		{
			while (dirent* e = readdir(md))
			{
				std::string n = e->d_name;
				if (n.size() > 5 && n.compare(n.size() - 5, 5, ".part") == 0)
				{
					unlink((musicDir_ + "/" + n).c_str());
					continue;
				}
				bool mfile = n.size() == 15 && n.compare(11, 4, ".m4a") == 0;
				if (!mfile) continue;
				std::string id = n.substr(0, 11);
				if (!btValidVideoId(id)) continue;
				bool known = false;
				for (const auto& it : items_)
					if (it.videoId == id && it.kind == DownloadKind::Music) { known = true; break; }
				if (!known) unlink((musicDir_ + "/" + n).c_str());
			}
			closedir(md);
		}
		unlink((stateDir_ + "/downloads.tsv.tmp").c_str());
		inited_ = true;
		version_.fetch_add(1);
	}
	worker_ = std::thread([this] { workerLoop(); });
	btLog("dl: service ready dir=%s saved=%zu", downloadsDir_.c_str(), saved);
}

void DownloadService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (!inited_) return;
		stop_ = true;
		queue_.clear();
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
	{
		std::lock_guard<std::mutex> g(m_);
		inited_ = false;
		version_.fetch_add(1);
	}
}

bool DownloadService::isCurrent(const std::string& id, uint64_t jobId) const
{
	std::lock_guard<std::mutex> g(m_);
	if (stop_) return false;
	for (const auto& e : items_)
		if (e.videoId == id && e.jobId == jobId) return true;
	return false;
}

bool DownloadService::currentState(const std::string& id, uint64_t jobId, DownloadEntry* out) const
{
	std::lock_guard<std::mutex> g(m_);
	for (const auto& e : items_)
		if (e.videoId == id && e.jobId == jobId)
		{
			if (out) *out = e;
			return true;
		}
	return false;
}

DownloadEntry DownloadService::statusFor(const std::string& videoId) const
{
	std::lock_guard<std::mutex> g(m_);
	for (const auto& e : items_)
		if (e.videoId == videoId) return e;
	return DownloadEntry{};
}

std::vector<DownloadEntry> DownloadService::snapshot() const
{
	std::lock_guard<std::mutex> g(m_);
	return items_;
}

long long DownloadService::freeBytes() const
{
	if (downloadsDir_.empty()) return 0;
	struct statvfs st;
	if (statvfs(downloadsDir_.c_str(), &st) != 0) return 0;
	return (long long)st.f_bavail * (long long)st.f_frsize;
}

void DownloadService::loadIndexLocked()
{
	std::ifstream f(stateDir_ + "/downloads.tsv");
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		std::vector<std::string> fields;
		size_t p = 0;
		bool valid = true;
		for (int i = 0; i < 5; i++)
		{
			size_t t = line.find('\t', p);
			if (t == std::string::npos) { valid = false; break; }
			fields.push_back(line.substr(p, t - p));
			p = t + 1;
		}
		if (!valid) continue;
		fields.push_back(line.substr(p));
		if (fields.size() != 6) continue;
		const std::string& id = fields[0];
		if (!btValidVideoId(id)) continue;
		int quality = atoi(fields[2].c_str());
		DownloadKind kind = (quality == 0) ? DownloadKind::Music : DownloadKind::Video;
		if (kind == DownloadKind::Video && quality != 360 && quality != 480 && quality != 720) quality = 480;
		long long storedBytes = atoll(fields[3].c_str());
		DownloadEntry e;
		e.videoId = id;
		e.duration = fields[1];
		e.kind = kind;
		e.quality = kind == DownloadKind::Music ? 0 : quality;
		e.title = fields[4].empty() ? id : fields[4];
		e.channel = fields[5];
		struct stat vs, as;
		if (kind == DownloadKind::Music)
		{
			e.audioPath = musicDir_ + "/" + id + ".m4a";
			if (stat(e.audioPath.c_str(), &as) != 0 || !S_ISREG(as.st_mode) || as.st_size <= 0) continue;
			e.bytes = (long long)as.st_size;
		}
		else
		{
			e.videoPath = downloadsDir_ + "/" + id + ".v.mp4";
			e.audioPath = downloadsDir_ + "/" + id + ".a.m4a";
			if (stat(e.videoPath.c_str(), &vs) != 0 || !S_ISREG(vs.st_mode) || vs.st_size <= 0) continue;
			// Muxed single-file downloads legitimately have no separate audio file.
			if (stat(e.audioPath.c_str(), &as) == 0 && S_ISREG(as.st_mode) && as.st_size > 0)
				e.bytes = (long long)vs.st_size + (long long)as.st_size;
			else
			{
				e.audioPath.clear();
				e.bytes = (long long)vs.st_size;
			}
		}
		if (e.bytes <= 0) e.bytes = storedBytes;
		e.bytesDone = e.bytes;
		e.totalBytes = e.bytes;
		e.progress = 100;
		e.state = DownloadState::Done;
		items_.push_back(std::move(e));
	}
}

bool DownloadService::saveIndexLocked()
{
	if (stateDir_.empty()) return false;
	std::string path = stateDir_ + "/downloads.tsv";
	std::string tmp = indexTemp_;
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f)
	{
		btLog("dl: could not write index %s", path.c_str());
		return false;
	}
	bool ok = fprintf(f, "# BananaTube saved videos (offline files on this device)\n") >= 0;
	for (const auto& e : items_)
	{
		if (e.state != DownloadState::Done || !btValidVideoId(e.videoId)) continue;
		int q = (e.kind == DownloadKind::Music) ? 0 : e.quality;
		if (fprintf(f, "%s\t%s\t%d\t%lld\t%s\t%s\n", e.videoId.c_str(), dlSanitize(e.duration).c_str(), q,
		            e.bytes, dlSanitize(e.title).c_str(), dlSanitize(e.channel).c_str()) < 0)
		{
			ok = false;
			break;
		}
	}
	if (ok && fflush(f) != 0) ok = false;
	if (ok && fsync(fileno(f)) != 0) ok = false;
	if (fclose(f) != 0) ok = false;
	if (!ok)
	{
		unlink(tmp.c_str());
		btLog("dl: could not write index %s", path.c_str());
		return false;
	}
	if (rename(tmp.c_str(), path.c_str()) != 0)
	{
		unlink(tmp.c_str());
		btLog("dl: could not replace index %s", path.c_str());
		return false;
	}
	return true;
}

bool DownloadService::request(const std::string& videoId, const std::string& title, const std::string& channel,
                              const std::string& duration, int quality, DownloadKind kind)
{
	if (!btValidVideoId(videoId)) return false;
	if (kind == DownloadKind::Music) quality = 0;
	else if (quality != 360 && quality != 480 && quality != 720) quality = 480;
	std::string vpath = kind == DownloadKind::Music ? std::string() : (downloadsDir_ + "/" + videoId + ".v.mp4");
	std::string apath = kind == DownloadKind::Music ? (musicDir_ + "/" + videoId + ".m4a") : (downloadsDir_ + "/" + videoId + ".a.m4a");
	std::lock_guard<std::mutex> g(m_);
	if (stop_ || !inited_) return false;
	for (auto& e : items_)
	{
		if (e.videoId != videoId) continue;
		if (e.state == DownloadState::Done || e.state == DownloadState::Queued || e.state == DownloadState::Resolving ||
		    e.state == DownloadState::Downloading)
			return false;
		// Retry a failed download with a new job token; allow choosing a different kind/quality.
		e.jobId = ++nextJob_;
		e.state = DownloadState::Queued;
		e.kind = kind;
		e.quality = quality;
		e.videoPath = vpath;
		e.audioPath = apath;
		if (!title.empty()) e.title = title;
		if (!channel.empty()) e.channel = channel;
		if (!duration.empty()) e.duration = duration;
		e.error.clear();
		e.bytes = e.bytesDone = e.totalBytes = 0;
		e.progress = 0;
		queue_.push_back(Job{videoId, e.jobId});
		version_.fetch_add(1);
		btLog("dl: queued %s %s (retry)", videoId.c_str(),
		      kind == DownloadKind::Music ? "music" : ("quality=" + std::to_string(quality) + "p").c_str());
		cv_.notify_one();
		return true;
	}
	DownloadEntry e;
	e.videoId = videoId;
	e.title = title.empty() ? videoId : title;
	e.channel = channel;
	e.duration = duration;
	e.kind = kind;
	e.quality = quality;
	e.state = DownloadState::Queued;
	e.jobId = ++nextJob_;
	e.videoPath = vpath;
	e.audioPath = apath;
	items_.insert(items_.begin(), e);
	queue_.push_back(Job{videoId, e.jobId});
	version_.fetch_add(1);
	btLog("dl: queued %s %s", videoId.c_str(),
	      kind == DownloadKind::Music ? "music" : ("quality=" + std::to_string(quality) + "p").c_str());
	cv_.notify_one();
	return true;
}

bool DownloadService::remove(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return false;
	std::lock_guard<std::mutex> g(m_);
	bool found = false;
	for (auto it = items_.begin(); it != items_.end(); ++it)
	{
		if (it->videoId != videoId) continue;
		found = true;
		std::string v = it->videoPath.empty() ? downloadsDir_ + "/" + videoId + ".v.mp4" : it->videoPath;
		std::string a = it->audioPath.empty() ? downloadsDir_ + "/" + videoId + ".a.m4a" : it->audioPath;
		std::string m = musicDir_ + "/" + videoId + ".m4a";
		if (it->state == DownloadState::Done || it->state == DownloadState::Failed || it->state == DownloadState::Queued ||
		    it->state == DownloadState::Resolving || it->state == DownloadState::Downloading)
		{
			unlink(v.c_str());
			unlink(a.c_str());
			unlink((v + ".part").c_str());
			unlink((a + ".part").c_str());
			unlink(m.c_str());
			unlink((m + ".part").c_str());
			cleanupFiles(videoId);
		}
		items_.erase(it);
		break;
	}
	if (!found) return false;
	if (inited_) saveIndexLocked();
	version_.fetch_add(1);
	btLog("dl: removed %s", videoId.c_str());
	return true;
}

bool DownloadService::resolve(const Job& job, int quality, int clientMode, std::string& err, ResolvedMedia& media,
                              long long& elapsedMs)
{
	// Keep the resolver's visitor cache separate from the main UI resolver so two python processes
	// never race on the same cache temp file. Background downloads stay on the isolated Python
	// resolver path so they never contend with the UI's in-process native resolver worker.
	Extractor ex;
	std::string e;
	std::string url = "https://www.youtube.com/watch?v=" + job.videoId;
	std::string resolverStateDir = stateDir_ + "/downloads-resolver";
	long long t0 = btNowMs();
	if (!ex.start(url, appRoot_, quality, e, clientMode, resolverStateDir, false, false, false))
	{
		err = e.empty() ? "Could not start resolver" : e;
		return false;
	}
	while (ex.status() == Extractor::Status::Running)
	{
		if (!isCurrent(job.videoId, job.jobId)) ex.cancel();
		ex.poll();
		if (ex.status() == Extractor::Status::Running) usleep(20000);
	}
	elapsedMs = btNowMs() - t0;
	if (ex.status() == Extractor::Status::Done)
	{
		media = ex.media();
		return true;
	}
	err = ex.error();
	if (err.empty()) err = "Could not resolve video";
	return false;
}

void DownloadService::updateProgress(const std::string& id, uint64_t jobId, bool isAudio, long long baseBytes, long long fileDone,
                                     long long fileTotal)
{
	std::lock_guard<std::mutex> g(m_);
	for (auto& e : items_)
	{
		if (e.videoId != id || e.jobId != jobId) return;
		if (e.state != DownloadState::Downloading) return;
		long long done = baseBytes + fileDone;
		long long total = 0;
		if (isAudio)
		{
			if (baseBytes > 0 && fileTotal > 0) total = baseBytes + fileTotal;
			else if (baseBytes > 0) total = baseBytes;
			else if (fileTotal > 0) total = fileTotal;
		}
		else
		{
			if (fileTotal > 0) total = fileTotal;
		}
		e.bytesDone = done;
		if (total > 0) e.totalBytes = total;
		// The audio stream is fetched after the video. Keep the bar at 99% during that short
		// finishing stage so it never jumps backwards when the audio size becomes known.
		if (isAudio) e.progress = 99;
		else if (fileTotal > 0)
		{
			long long pct = done * 100 / fileTotal;
			if (pct < 0) pct = 0;
			if (pct > 99) pct = 99;
			e.progress = (int)pct;
		}
		version_.fetch_add(1);
		return;
	}
}

void DownloadService::cleanupFiles(const std::string& id) const
{
	unlink((downloadsDir_ + "/" + id + ".v.part").c_str());
	unlink((downloadsDir_ + "/" + id + ".a.part").c_str());
	unlink((downloadsDir_ + "/" + id + ".v.mp4.part").c_str());
	unlink((downloadsDir_ + "/" + id + ".a.m4a.part").c_str());
	unlink((downloadsDir_ + "/" + id + ".v.mp4").c_str());
	unlink((downloadsDir_ + "/" + id + ".a.m4a").c_str());
	unlink((musicDir_ + "/" + id + ".m4a.part").c_str());
	unlink((musicDir_ + "/" + id + ".m4a").c_str());
}

bool DownloadService::downloadRange(const Job& job, const std::string& url, const std::string& path, long long maxBytes,
                                    bool isAudio, long long baseBytes, long long& bytesOut, std::string& err, bool& cancelled)
{
	bytesOut = 0;
	err.clear();
	cancelled = false;
	if (!dlHttps(url)) { err = "No downloadable stream URL"; return false; }
	if (!isCurrent(job.videoId, job.jobId)) { cancelled = true; err = "cancelled"; return false; }
	std::string part = path + ".part";
	unlink(part.c_str());
	int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) { err = "Could not create download file"; return false; }
	FILE* f = fdopen(fd, "wb");
	if (!f) { close(fd); unlink(part.c_str()); err = "Could not open download file"; return false; }
	CURL* c = curl_easy_init();
	if (!c) { fclose(f); unlink(part.c_str()); err = "Could not start downloader"; return false; }
	DownloadCurlCtx ctx;
	ctx.svc = this;
	ctx.id = job.videoId;
	ctx.jobId = job.jobId;
	ctx.f = f;
	ctx.maxBytes = maxBytes;
	struct curl_slist* hdrs = nullptr;
	hdrs = curl_slist_append(hdrs, "Accept-Encoding: identity");
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36");
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 90L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 12L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, DownloadCurlCtx::xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctx);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, DownloadCurlCtx::writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
	curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, DownloadCurlCtx::headerCb);
	curl_easy_setopt(c, CURLOPT_HEADERDATA, &ctx);

	long long offset = 0;
	bool ok = false;
	std::string lerr;
	for (;;)
	{
		if (ctx.totalGot >= maxBytes) { lerr = "File is too large to save"; break; }
		if (freeBytes() < kMinFreeDuring) { lerr = "Not enough free space"; break; }
		long long end = offset + kChunkBytes - 1;
		if (end >= maxBytes) end = maxBytes - 1;
		char range[64];
		snprintf(range, sizeof range, "%lld-%lld", offset, end);
		bool gotChunk = false, fatal = false;
		long long chunkStartOff = offset;
		for (int tries = 0; tries < 3; tries++)
		{
			if (!isCurrent(job.videoId, job.jobId)) { ctx.cancelled = true; lerr = "cancelled"; fatal = true; break; }
			long long totalBefore = ctx.totalGot;
			ctx.chunkGot = 0;
			ctx.rangeTotal = -1;
			ctx.contentLength = -1;
			ctx.overflow = false;
			ctx.writeError = false;
			curl_easy_setopt(c, CURLOPT_RANGE, range);
			CURLcode rc = curl_easy_perform(c);
			long code = 0;
			curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
			if (ctx.cancelled || !isCurrent(job.videoId, job.jobId))
			{
				ctx.cancelled = true;
				lerr = "cancelled";
				fatal = true;
				break;
			}
			if (ctx.writeError)
			{
				lerr = "Could not write download file";
				fatal = true;
				break;
			}
			if (ctx.overflow || (ctx.rangeTotal > 0 && ctx.rangeTotal > maxBytes) || ctx.contentLength > maxBytes)
			{
				lerr = "File is too large to save";
				fatal = true;
				break;
			}
			auto rewindChunk = [&]() {
				fflush(f);
				ftruncate(fileno(f), (off_t)totalBefore);
				fseek(f, (long)totalBefore, SEEK_SET);
				ctx.totalGot = totalBefore;
				ctx.chunkGot = 0;
			};
			if (rc != CURLE_OK)
			{
				lerr = std::string("Download error: ") + curl_easy_strerror(rc);
				if (tries < 2) { rewindChunk(); usleep(300000); continue; }
				fatal = true;
				break;
			}
			if (code == 200)
			{
				if (offset != 0) { lerr = "Server ignored range request"; fatal = true; break; }
				if (ctx.totalGot <= 0) { lerr = "Empty download"; fatal = true; break; }
				ok = true;
				gotChunk = true;
				break;
			}
			if (code == 416)
			{
				// The body of a 416 is an error page, not media; drop anything it wrote before deciding.
				rewindChunk();
				if (offset > 0) { ok = true; gotChunk = true; break; }
				lerr = "File unavailable (HTTP 416)";
				fatal = true;
				break;
			}
			if (code == 401 || code == 403 || code == 410)
			{
				lerr = "media HTTP " + std::to_string(code);
				fatal = true;
				break;
			}
			if (code == 206)
			{
				if (ctx.chunkGot <= 0)
				{
					lerr = "Empty download range";
					fatal = true;
					break;
				}
				offset = chunkStartOff + ctx.chunkGot;
				if (ctx.rangeTotal > 0)
				{
					if (offset >= ctx.rangeTotal) { ok = true; gotChunk = true; break; }
				}
				else if (offset >= maxBytes)
				{
					// No Content-Range total: hitting the cap might truncate a larger file.
					lerr = "File is too large to save";
					fatal = true;
					break;
				}
				gotChunk = true;
				break;
			}
			lerr = "media HTTP " + std::to_string(code);
			if ((code >= 500 || code == 429) && tries < 2)
			{
				rewindChunk();
				usleep(300000);
				continue;
			}
			fatal = true;
			break;
		}
		if (ctx.cancelled) { cancelled = true; break; }
		if (!gotChunk)
		{
			if (lerr.empty()) lerr = "Download failed";
			break;
		}
		updateProgress(job.videoId, job.jobId, isAudio, baseBytes, ctx.totalGot,
		               ctx.rangeTotal > 0 ? ctx.rangeTotal : (ctx.contentLength > 0 ? ctx.contentLength : -1));
		if (ok) break;
		if (fatal) break;
	}
	curl_easy_cleanup(c);
	curl_slist_free_all(hdrs);
	bool writeOk = fflush(f) == 0;
	if (writeOk && fsync(fileno(f)) != 0) writeOk = false;
	if (fclose(f) != 0) writeOk = false;
	if (!writeOk)
	{
		unlink(part.c_str());
		cancelled = ctx.cancelled;
		err = ctx.cancelled ? "cancelled" : "Could not write download file";
		return false;
	}
	if (!ok || ctx.cancelled)
	{
		unlink(part.c_str());
		if (ctx.cancelled) cancelled = true;
		err = cancelled ? "cancelled" : (lerr.empty() ? "Download failed" : lerr);
		return false;
	}
	if (ctx.totalGot <= 0)
	{
		unlink(part.c_str());
		err = "Empty download";
		return false;
	}
	if (rename(part.c_str(), path.c_str()) != 0)
	{
		unlink(part.c_str());
		err = "Could not save download file";
		return false;
	}
	bytesOut = ctx.totalGot;
	return true;
}

void DownloadService::processJob(const Job& job)
{
	const std::string id = job.videoId;
	int quality = 480;
	DownloadKind kind = DownloadKind::Video;
	{
		DownloadEntry e;
		if (!currentState(id, job.jobId, &e)) return;
		quality = e.quality;
		kind = e.kind;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		bool found = false;
		for (auto& e : items_)
		{
			if (e.videoId != id || e.jobId != job.jobId) continue;
			e.state = DownloadState::Resolving;
			e.error.clear();
			e.bytes = e.bytesDone = e.totalBytes = 0;
			e.progress = 0;
			found = true;
			break;
		}
		if (!found) return;
		version_.fetch_add(1);
	}
	if (kind == DownloadKind::Music)
		btLog("dl: resolving %s music (audio only)", id.c_str());
	else
		btLog("dl: resolving %s quality=%dp", id.c_str(), quality);
	long long t0 = btNowMs();
	std::string lastErr;
	bool done = false;
	std::string finalV = downloadsDir_ + "/" + id + ".v.mp4";
	std::string finalA = kind == DownloadKind::Music ? (musicDir_ + "/" + id + ".m4a") : (downloadsDir_ + "/" + id + ".a.m4a");
	int resolveQuality = kind == DownloadKind::Music ? 480 : quality;

	for (int attempt = 0; attempt < 2 && !done; attempt++)
	{
		cleanupFiles(id);
		if (!isCurrent(id, job.jobId)) return;
		ResolvedMedia media;
		std::string rerr;
		long long resolveMs = 0;
		bool rok = resolve(job, resolveQuality, attempt == 0 ? 0 : 1, rerr, media, resolveMs);
		if (!isCurrent(id, job.jobId))
		{
			cleanupFiles(id);
			return;
		}
		if (!rok)
		{
			lastErr = rerr.empty() ? "Could not resolve video" : rerr;
			btLog("dl: resolve attempt %d failed for %s after %lld ms: %s", attempt + 1, id.c_str(), resolveMs, lastErr.c_str());
			continue;
		}
		if (media.live)
		{
			lastErr = "Live videos can't be downloaded";
			break;
		}
		if (kind == DownloadKind::Music)
		{
			if (media.audioUrl.empty() || !dlHttps(media.audioUrl))
			{
				lastErr = "No audio-only stream found";
				if (attempt == 0) continue;
				break;
			}
		}
		else if (!dlHttps(media.videoUrl) || (!media.audioUrl.empty() && !dlHttps(media.audioUrl)))
		{
			lastErr = "No downloadable streams found";
			break;
		}
		{
			std::lock_guard<std::mutex> g(m_);
			bool found = false;
			for (auto& e : items_)
			{
				if (e.videoId != id || e.jobId != job.jobId) continue;
				if (!media.title.empty()) e.title = media.title;
				if (!media.uploader.empty()) e.channel = media.uploader;
				if (media.duration > 0) e.duration = dlFormatDuration(media.duration);
				e.state = DownloadState::Downloading;
				e.error.clear();
				e.bytes = e.bytesDone = e.totalBytes = 0;
				e.progress = 0;
				found = true;
				break;
			}
			if (!found) return;
			version_.fetch_add(1);
		}
		btLog("dl: resolved %s in %lld ms; downloading", id.c_str(), resolveMs);
		if (freeBytes() < kMinFreeBefore)
		{
			lastErr = "Not enough free space";
			break;
		}
		long long vbytes = 0, abytes = 0;
		bool cancelled = false;
		std::string derr;
		if (kind == DownloadKind::Music)
		{
			bool aok = downloadRange(job, media.audioUrl, finalA, kMaxAudioBytes, false, 0, abytes, derr, cancelled);
			if (!aok)
			{
				cleanupFiles(id);
				if (cancelled || !isCurrent(id, job.jobId)) return;
				lastErr = derr.empty() ? "Could not download music" : derr;
				btLog("dl: music download attempt %d failed for %s: %s", attempt + 1, id.c_str(), lastErr.c_str());
				if (attempt == 0 && dlRetryableUrlError(lastErr)) continue;
				break;
			}
		}
		else
		{
			bool vok = downloadRange(job, media.videoUrl, finalV, kMaxVideoBytes, false, 0, vbytes, derr, cancelled);
			if (!vok)
			{
				cleanupFiles(id);
				if (cancelled || !isCurrent(id, job.jobId)) return;
				lastErr = derr.empty() ? "Could not download video" : derr;
				btLog("dl: video download attempt %d failed for %s: %s", attempt + 1, id.c_str(), lastErr.c_str());
				if (attempt == 0 && dlRetryableUrlError(lastErr)) continue;
				break;
			}
			if (!media.audioUrl.empty())
			{
				bool aok = downloadRange(job, media.audioUrl, finalA, kMaxAudioBytes, true, vbytes, abytes, derr, cancelled);
				if (!aok)
				{
					cleanupFiles(id);
					if (cancelled || !isCurrent(id, job.jobId)) return;
					lastErr = derr.empty() ? "Could not download audio" : derr;
					btLog("dl: audio download attempt %d failed for %s: %s", attempt + 1, id.c_str(), lastErr.c_str());
					if (attempt == 0 && dlRetryableUrlError(lastErr)) continue;
					break;
				}
			}
		}
		// Required files exist (downloadRange renamed .part files); a muxed video has video only,
		// and a Music download has only the audio file under downloads/music.
		long long total = vbytes + abytes;
		bool finalOk = false;
		{
			std::lock_guard<std::mutex> g(m_);
			bool current = false;
			if (!stop_)
				for (const auto& e : items_)
					if (e.videoId == id && e.jobId == job.jobId && e.state == DownloadState::Downloading) { current = true; break; }
			if (current)
			{
				for (auto& e : items_)
				{
					if (e.videoId != id || e.jobId != job.jobId) continue;
					e.state = DownloadState::Done;
					e.kind = kind;
					e.quality = kind == DownloadKind::Music ? 0 : quality;
					e.bytes = total;
					e.bytesDone = total;
					e.totalBytes = total;
					e.progress = 100;
					e.error.clear();
					e.videoPath = kind == DownloadKind::Music ? std::string() : finalV;
					if (kind == DownloadKind::Music) e.audioPath = finalA;
					else e.audioPath = media.audioUrl.empty() ? std::string() : finalA;
					if (saveIndexLocked())
					{
						version_.fetch_add(1);
						finalOk = true;
					}
					else
					{
						e.state = DownloadState::Failed;
						e.error = "Could not save download index";
						e.bytes = 0;
						e.bytesDone = e.totalBytes = 0;
						e.progress = 0;
						e.audioPath.clear();
						version_.fetch_add(1);
					}
					break;
				}
			}
		}
		if (finalOk)
		{
			if (kind == DownloadKind::Music)
				btLog("dl: complete %s bytes=%lld music in %lld ms", id.c_str(), total, btNowMs() - t0);
			else
				btLog("dl: complete %s bytes=%lld quality=%dp in %lld ms", id.c_str(), total, quality, btNowMs() - t0);
			done = true;
		}
		else
		{
			cleanupFiles(id);
			bool still = isCurrent(id, job.jobId);
			if (still)
			{
				std::lock_guard<std::mutex> g(m_);
				for (auto& e : items_)
					if (e.videoId == id && e.jobId == job.jobId && e.state == DownloadState::Failed &&
					    e.error == "Could not save download index")
					{
						btLog("dl: failed %s: %s", id.c_str(), e.error.c_str());
						break;
					}
			}
			return;
		}
	}
	if (done) return;
	cleanupFiles(id);
	{
		std::lock_guard<std::mutex> g(m_);
		for (auto& e : items_)
		{
			if (e.videoId != id || e.jobId != job.jobId) continue;
			e.state = DownloadState::Failed;
			e.error = lastErr.empty() ? "Download failed" : lastErr;
			e.progress = 0;
			e.bytesDone = e.totalBytes = 0;
			e.bytes = 0;
			version_.fetch_add(1);
			break;
		}
	}
	btLog("dl: failed %s: %s", id.c_str(), lastErr.empty() ? "Download failed" : lastErr.c_str());
}

void DownloadService::workerLoop()
{
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
			if (stop_) break;
			if (queue_.empty()) continue;
			job = queue_.front();
			queue_.pop_front();
		}
		if (!isCurrent(job.videoId, job.jobId)) continue;
		processJob(job);
	}
}
