// BananaTube - offline video downloads (background resolver + Range downloader + local catalog).
// Files and metadata stay in <stateDir>/downloads on this device; no account token is used or logged.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class DownloadState { Queued, Resolving, Downloading, Done, Failed };
enum class DownloadKind { Video, Music };

struct ResolvedMedia;

struct DownloadEntry
{
	std::string videoId;
	std::string title;
	std::string channel;
	std::string duration;
	DownloadKind kind = DownloadKind::Video;
	int quality = 480;
	DownloadState state = DownloadState::Queued;
	long long bytes = 0;       // completed size (video + audio)
	long long bytesDone = 0;   // current progress bytes
	long long totalBytes = 0;  // known total while downloading (0 if not known yet)
	int progress = 0;          // 0..100
	std::string error;
	std::string videoPath;
	std::string audioPath;
	uint64_t jobId = 0;
};

class DownloadService
{
public:
	DownloadService() = default;
	~DownloadService();
	void init(const std::string& appRoot, const std::string& stateDir);
	void shutdown();

	// Starts a download (or retries a failed one). Returns false if already saved or active.
	bool request(const std::string& videoId, const std::string& title, const std::string& channel, const std::string& duration,
	             int quality, DownloadKind kind = DownloadKind::Video);
	// Cancels an active/queued download or deletes a saved/failed item and its files.
	bool remove(const std::string& videoId);

	DownloadEntry statusFor(const std::string& videoId) const;
	std::vector<DownloadEntry> snapshot() const;
	uint64_t version() const { return version_.load(); }
	long long freeBytes() const;
	const std::string& dir() const { return downloadsDir_; }

private:
	struct Job
	{
		std::string videoId;
		uint64_t jobId = 0;
	};
	void workerLoop();
	void processJob(const Job& job);
	bool resolve(const Job& job, int quality, int clientMode, std::string& err, ResolvedMedia& media, long long& elapsedMs);
	bool downloadRange(const Job& job, const std::string& url, const std::string& path, long long maxBytes, bool isAudio,
	                   long long baseBytes, long long& bytesOut, std::string& err, bool& cancelled);
	bool isCurrent(const std::string& id, uint64_t jobId) const;
	void updateProgress(const std::string& id, uint64_t jobId, bool isAudio, long long baseBytes, long long fileDone,
	                    long long fileTotal);
	void cleanupFiles(const std::string& id) const;
	void loadIndexLocked();
	bool saveIndexLocked();
	bool currentState(const std::string& id, uint64_t jobId, DownloadEntry* out) const;
	friend struct DownloadCurlCtx;

	std::string appRoot_, stateDir_, downloadsDir_, musicDir_;
	std::string indexTemp_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	std::thread worker_;
	bool stop_ = true;
	bool inited_ = false;
	std::vector<DownloadEntry> items_;
	std::deque<Job> queue_;
	uint64_t nextJob_ = 0;
	std::atomic<uint64_t> version_{0};
};
