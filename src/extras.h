// BananaTube Phase 6 - read-only third-party metadata (Return YouTube Dislike + DeArrow title branding).
// Optional community services; no account/cookies are used and failures never block browsing or playback.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

struct RydInfo
{
	bool ok = false;
	long long likes = 0;
	long long dislikes = 0;
	double rating = 0;
};

class ExtrasService
{
public:
	ExtrasService();
	~ExtrasService();
	void shutdown();
	// Fetches only the requested metadata (cached on disk for 24 h; in-memory backoff on network errors).
	void request(const std::string& videoId, const std::string& stateDir, bool wantRyd, bool wantDeArrow);
	uint64_t version() const { return version_.load(); }
	RydInfo ryd(const std::string& videoId) const;
	std::string deTitle(const std::string& videoId) const;
	bool rydTried(const std::string& videoId) const;
	bool deTried(const std::string& videoId) const;
	static std::string cacheFilePath(const std::string& stateDir, const std::string& videoId);

private:
	struct Entry
	{
		bool rydTried = false;
		RydInfo ryd;
		bool deTried = false;
		std::string deTitle;
		long long failAt = 0;
	};
	struct Job
	{
		std::string videoId, stateDir;
		bool wantRyd = false, wantDeArrow = false;
		uint64_t gen = 0;
	};

	void workerLoop();
	Entry fetchEntry(const Job& job, bool& netFail);
	bool httpGet(const std::string& url, std::string& body, long& code, uint64_t gen, std::string& err);
	RydInfo parseRyd(const std::string& body);
	std::string parseDeArrow(const std::string& body, const std::string& videoId);
	bool loadCache(const std::string& path, Entry& e);
	void writeCache(const std::string& path, const Entry& e);
	void trimCache(const std::string& dir, long long now, const std::string& keep);

	std::thread worker_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false, hasJob_ = false, busy_ = false;
	Job job_;
	std::string busyId_;
	uint64_t jobGen_ = 0;
	std::atomic<uint64_t> cancelGen_{0};
	std::unordered_map<std::string, Entry> entries_;
	std::set<std::string> cacheChecked_;
	std::atomic<uint64_t> version_{0};
};
