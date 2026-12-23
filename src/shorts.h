// BananaTube 0.9 - Shorts mode background services (feed, media prefetch, read-only comments).
// All network/media work runs off the UI thread with single in-flight requests and bounded caches.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "extractor.h"

struct ShortFeedItem
{
	std::string videoId;
	std::string title;
	std::string channel;
};

struct ShortFeedSnapshot
{
	std::vector<ShortFeedItem> items;
	bool loading = false;
	bool failed = false;
	bool ended = false;
	std::string error;
	uint64_t version = 0;
};

class GoogleAuthService;

class ShortsFeed
{
public:
	void setAuth(GoogleAuthService* auth) { auth_ = auth; }
	void start(const std::string& seedVideoId, bool includeSeedItem = true);
	void stop();
	void requestMore();
	void retry();
	ShortFeedSnapshot snapshot() const;

private:
	void worker();
	bool fetchSequence(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next, std::string& err,
	                    uint64_t gen);
	bool fetchSearch(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next, std::string& err,
	                 uint64_t gen);
	bool fetchTvInitial(bool personal, std::vector<ShortFeedItem>& out, std::string& next, std::string& err, uint64_t gen,
	                    const std::function<void(const std::string&)>& onFirst);
	bool fetchTvMore(const std::string& continuation, std::vector<ShortFeedItem>& out, std::string& next, std::string& err,
	                 uint64_t gen);
	bool fetchItemWatch(const std::string& bearer, std::string& firstId, std::string& sequenceContinuation, std::string& err,
	                    uint64_t gen);
	bool fetchTvSequence(const std::string& bodyExtra, const std::string& bearer, std::vector<ShortFeedItem>& out,
	                     std::string& next, std::string& err, uint64_t gen);
	void wake();

	GoogleAuthService* auth_ = nullptr;

	std::thread thread_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false;
	bool wantMore_ = false;
	bool retryRequested_ = false;
	std::atomic<uint64_t> gen_{0};

	// published snapshot state (guarded by m_)
	std::vector<ShortFeedItem> items_;
	std::set<std::string> seen_;
	bool loading_ = false;
	bool failed_ = false;
	bool ended_ = false;
	std::string error_;
	uint64_t version_ = 0;

	// worker-only state
	std::string seed_;
	bool includeSeedItem_ = true;
	bool usingSearch_ = false;
	bool usingTv_ = false;
	bool personal_ = false;
	std::string continuation_;
	long long failedAt_ = 0;
};

enum class ShortPrefetchState { None, Resolving, Downloading, Ready, Failed };

struct ShortMediaSnapshot
{
	ShortPrefetchState state = ShortPrefetchState::None;
	std::string videoPath;
	std::string audioPath;
	ResolvedMedia media;
	std::string error;
	long long resolveMs = 0;
	long long downloadMs = 0;
	long long bytes = 0;
	long long updatedMs = 0;
};

// Prefetches upcoming Shorts' media (fast resolver + bounded local download) in one background worker.
class ShortsPrefetcher
{
public:
	void start(const std::string& appRoot, const std::string& stateDir, int quality);
	void stop();
	void setPlan(const std::vector<std::string>& prefetchIds, const std::vector<std::string>& keepIds,
	              const std::string& protectedId);
	ShortMediaSnapshot stateFor(const std::string& videoId) const;
	bool stillWanted(const std::string& videoId) const;
	void setDownloadGate(bool allowed) { downloadGate_.store(allowed, std::memory_order_relaxed); }
	void setAudioGate(bool allowed) { audioGate_.store(allowed, std::memory_order_relaxed); }
	uint64_t version() const { return version_.load(std::memory_order_relaxed); }
	void cleanupAll();

private:
	struct Entry
	{
		ShortPrefetchState state = ShortPrefetchState::None;
		ResolvedMedia media;
		std::string error;
		long long resolveMs = 0, downloadMs = 0, bytes = 0, updatedMs = 0;
		long long failedAt = 0;
		bool audioTried = false;
	};
	void worker();
	void publish(const std::string& id, const Entry& e);
	void touchEntry(const std::string& id, const Entry& e);
	void evictLocked();
	bool deleteEntryFiles(const std::string& id, bool alsoFinal);
	bool isDesired(const std::string& id) const;
	bool downloadTo(const std::string& id, const std::string& url, const std::string& path, size_t maxBytes, long long& bytesOut,
	                std::string& err, int gateMode = 1);
	void cleanupDir();
	friend struct ShortsDlCtx;

	std::thread workers_[3];
	std::string appRoot_, stateDir_, cacheDir_;
	int quality_ = 360;
	mutable std::mutex m_;
	std::mutex downloadM_; // serializes downloads so the next Short finishes before later ones
	std::mutex audioM_; // serializes early audio-only prefetch in swipe order
	std::condition_variable cv_;
	bool stop_ = false;
	uint64_t wakeGen_ = 0;
	std::atomic<bool> abortFlag_{false};
	std::atomic<bool> downloadGate_{true};
	std::atomic<bool> audioGate_{true};
	std::vector<std::string> prefetchIds_;
	std::set<std::string> keepIds_;
	std::string protectedId_;
	std::map<std::string, Entry> entries_;
	std::atomic<uint64_t> version_{0};
};

struct YtComment
{
	std::string id;
	std::string author;
	std::string text;
	std::string published;
	std::string likes;
	std::string replies;
	// Reply thread state (normal video Comments tab; Shorts leaves these unused/empty).
	std::string replyToken;
	int repliesState = 0; // 0 none, 1 pending, 2 loading, 3 loaded, 4 failed
	bool repliesTruncated = false;
	std::vector<YtComment> replyList;
};

enum class ShortCommentsState { None, Loading, Ready, More, Disabled, Failed };

struct ShortCommentsSnapshot
{
	ShortCommentsState state = ShortCommentsState::None;
	std::vector<YtComment> comments;
	bool hasMore = false;
	std::string error;
};

class ShortsComments
{
public:
	void start();
	void stop();
	void open(const std::string& videoId);
	void loadMore(const std::string& videoId);
	void retryMore(const std::string& videoId);
	void requestReplies(const std::string& videoId, const std::string& commentId);
	ShortCommentsSnapshot snapshot(const std::string& videoId) const;
	uint64_t version() const { return version_.load(std::memory_order_relaxed); }

private:
	struct Entry
	{
		ShortCommentsState state = ShortCommentsState::None;
		std::vector<YtComment> comments;
		std::set<std::string> seen;
		std::string nextToken;
		std::string error;
		int totalReplies = 0;
		uint64_t touched = 0;
	};
	struct Job
	{
		uint64_t gen = 0;
		std::string videoId;
		std::string targetId;
		int kind = 0; // 0 = initial page, 1 = more top-level comments, 2 = replies for targetId
		bool valid = false;
	};
	void worker();
	void wake();
	bool httpCommentsJob(const Job& job, std::string& err);
	bool fetchRepliesFor(const std::string& videoId, const std::string& commentId, uint64_t gen);
	bool isCancelled(uint64_t gen) const;

	std::thread thread_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false;
	bool started_ = false;
	Job job_;
	std::atomic<uint64_t> jobGen_{0};
	std::map<std::string, Entry> cache_;
	uint64_t touchSeq_ = 0;
	std::atomic<uint64_t> version_{0};
};
