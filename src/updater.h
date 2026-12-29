// BananaTube in-app updater (GitHub Releases): checks for a newer release, downloads the zip and verifies its
// published SHA-256. The verified zip is staged under <state>/update/pending.zip; launch.sh hands it to
// tools/apply-update.py on restart (exit code 42) or at the next launch, and the new version starts automatically.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

class UpdateService
{
public:
	enum class State { Idle, Checking, UpToDate, Available, Downloading, Ready, Failed };
	static constexpr int kRestartCode = 42;

	UpdateService();
	~UpdateService();

	void init(const std::string& stateDir, const std::string& currentVersion);
	void shutdown();
	void check();     // background: GitHub Releases latest -> Available / UpToDate / Failed
	void download();  // background: verify .sha256 asset + download zip -> staged Ready / Failed
	void cancel();

	State state() const { return st_.load(); }
	std::string availableVersion() const;
	std::string notes() const;
	std::string message() const;
	long long zipSize() const;
	int progress() const { return progress_.load(); }
	uint64_t version() const { return version_.load(std::memory_order_relaxed); }

	// x.y.z (optional leading v) numeric comparison: -1, 0, 1. Invalid versions compare as equal.
	static int compareVersions(const std::string& a, const std::string& b);

private:
	void joinWorker();
	void setFailed(const std::string& msg);
	void cleanupStaging();
	void bump() { version_.fetch_add(1, std::memory_order_relaxed); }
	bool fetchSmall(const std::string& url, size_t cap, std::string& body, long& code);
	bool downloadZip(const std::string& url, const std::string& path, long long expectedSize, long& code, bool& writeFailed);

	mutable std::mutex m_;
	std::atomic<State> st_{State::Idle};
	std::atomic<uint64_t> version_{0};
	std::atomic<bool> cancel_{false};
	std::atomic<int> progress_{-1};
	std::thread worker_;

	std::string stateDir_, currentVersion_;
	std::string availableVersion_, notes_, message_, shaUrl_, zipUrl_;
	long long zipSize_ = 0;
};
