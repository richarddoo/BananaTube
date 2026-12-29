// BananaTube Phase 5 - YouTube InnerTube metadata service (read-only, unauthenticated WEB client).
// Isolated behind this class so endpoints/client version can be updated or replaced without touching UI.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct YtItem
{
	std::string videoId;
	std::string title;
	std::string channel;
	std::string channelId;
	std::string avatarUrl; // channel avatar/thumbnail image URL when known
	std::string duration;
	std::string views;
	std::string published;
	std::string snippet;
	bool isChannel = false;
	bool isShort = false;
	bool isPlaylist = false;
	std::string playlistId;
	double resumeSeconds = 0;
	std::string subscribers;
	std::string description;
	std::string kidsCategory;
	std::string removeToken; // account watch-history feedback token (not persisted/logged)
};

struct YtFeedbackResult
{
	uint64_t id = 0;
	bool ok = false;
	std::string error;
};

struct YtSection
{
	std::string title;
	std::vector<YtItem> items;
};

struct YtPage
{
	std::vector<YtItem> items;
	std::string continuation;
	std::vector<YtSection> sections;
};

struct YtDetails
{
	std::string videoId;
	std::string title;
	std::string channel;
	std::string channelId;
	std::string channelAvatarUrl;
	std::string subscribers;
	std::string views;
	std::string published;
	std::string description;
	std::vector<YtItem> related;
	std::string continuation;
};

struct YtChannel
{
	std::string channelId;
	std::string title;
	std::string description;
	std::string subscribers;
	std::string avatarUrl;
	std::vector<YtItem> items;
	std::string continuation;
};

class GoogleAuthService;

class YouTubeService
{
public:
	enum Kind { None = 0, Search = 1, Next = 2, Channel = 3, HomeFeed = 4, AccountBrowse = 5, ClearHistory = 6 };
	enum Status { Idle = 0, Fetching = 1, Ready = 2, Failed = 3 };

	YouTubeService();
	~YouTubeService();
	void shutdown();
	// Cancels any queued/in-flight job without shutting the worker down (safe to call again).
	void cancel();

	void setHideShorts(bool on) { hideShorts_.store(on); }
	bool hideShorts() const { return hideShorts_.load(); }
	void setAuth(GoogleAuthService* auth) { auth_ = auth; }

	uint64_t search(const std::string& query, const std::string& continuation = "");
	uint64_t videoDetails(const std::string& videoId);
	uint64_t channel(const std::string& channelId, const std::string& continuation = "");
	uint64_t homeFeed();
	// Signed-in TVHTML5 browse for FEsubscriptions / FEhistory / FEplaylist_aggregation / VL<playlist>.
	uint64_t accountBrowse(const std::string& browseId, const std::string& continuation = "");
	// Signed-in TVHTML5 action that asks YouTube to clear the account's watch history.
	uint64_t clearWatchHistory();
	// Signed-in account feedback action (used with removeToken to remove one watch-history entry).
	// Runs on its own worker so page loads/deletes never cancel queued removals.
	uint64_t feedback(const std::string& token);
	uint64_t feedbackVersion() const { return feedbackVersion_.load(); }
	std::vector<YtFeedbackResult> takeFeedbackResults();

	uint64_t version() const { return version_.load(); }
	uint64_t resultId() const { return resultId_.load(); }
	uint64_t latestId() const { return latestId_.load(); }
	Kind resultKind() const { return (Kind)resultKind_.load(); }
	Status status() const { return (Status)status_.load(); }
	std::string error() const;
	YtPage page() const;
	YtDetails details() const;
	YtChannel channelInfo() const;

private:
	struct Job
	{
		Kind kind = None;
		std::string key;   // query / videoId / channelId
		std::string extra; // continuation token
		uint64_t id = 0;
	};

	uint64_t enqueue(Kind k, const std::string& key, const std::string& extra);
	void workerLoop();
	void feedbackLoop();
	bool perform(const Job& job, std::string& err);
	bool performFeedback(const std::string& token, std::string& err);

	struct FeedbackJob
	{
		uint64_t id = 0;
		std::string token;
	};

	std::thread worker_;
	std::thread feedbackWorker_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false;
	bool hasJob_ = false;
	Job job_;
	uint64_t nextId_ = 0;
	uint64_t jobGen_ = 0;
	std::atomic<uint64_t> cancelGen_{0};
	std::atomic<uint64_t> latestId_{0};

	mutable std::mutex feedbackM_;
	std::condition_variable feedbackCv_;
	std::deque<FeedbackJob> feedbackQueue_;
	std::vector<YtFeedbackResult> feedbackResults_;
	bool feedbackStop_ = false;
	uint64_t feedbackNextId_ = 0;

	std::string error_;
	YtPage page_;
	YtDetails details_;
	YtChannel channel_;
	std::atomic<int> status_{Idle};
	std::atomic<int> resultKind_{None};
	std::atomic<uint64_t> resultId_{0};
	std::atomic<uint64_t> version_{0};
	std::atomic<uint64_t> feedbackVersion_{0};
	std::atomic<bool> hideShorts_{true};
	GoogleAuthService* auth_ = nullptr;
	void* curl_ = nullptr;

	friend struct YtParser;
};
