// BananaTube local profile: imported YouTube subscriptions/history + anonymous For You recommendations.
// No account tokens are used. Imported data and recommendations live only in the state folder.
#pragma once
#include "youtube.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <thread>
#include <vector>

struct LocalSubInfo
{
	std::string channelId;
	std::string title;
	std::string url;
};

struct LocalHistoryInfo
{
	std::string videoId;
	long long watchedAt = 0;
	std::string title;
	std::string channel;
	std::string channelId;
};

struct LocalHomeTopic
{
	std::string id;
	std::string name;
	std::vector<YtItem> items;
};

class LocalProfileService
{
public:
	LocalProfileService();
	~LocalProfileService();
	void init(const std::string& appRoot, const std::string& stateDir);
	void shutdown();

	bool hasData() const;
	std::vector<LocalSubInfo> subscriptions() const;
	bool isSubscribed(const std::string& channelId) const;
	bool toggleSubscription(const std::string& channelId, const std::string& title);
	std::vector<LocalHistoryInfo> history() const;
	std::vector<YtItem> subscriptionItems() const;
	std::vector<YtItem> subscriptionFeed() const;
	long long subFeedBuiltAt() const;
	std::vector<YtItem> recommendations() const;
	std::vector<LocalHomeTopic> homeTopics() const;
	std::vector<std::string> shortsSeedIds(size_t max) const;
	size_t subsCount() const;
	size_t historyCount() const;
	size_t recCount() const;
	bool recBuilding() const;
	std::string recError() const;
	bool recStale() const;
	long long recBuiltAt() const;

	uint64_t version() const { return version_.load(); }
	uint64_t recVersion() const { return recVersion_.load(); }
	uint64_t uiVersion() const { return uiVersion_.load(); }

	// Local Wi-Fi upload session for the Takeout importer.
	void startImportSession(int parentPid);
	void stopImportSession();
	bool importSessionActive() const;
	bool importReady() const;
	std::string importUrl() const;
	std::string importPhase() const;
	std::string importMessage() const;
	std::string lastImportMessage() const;

	void refreshRecommendations(bool force);
	// Ignores the current history.tsv mtime for automatic For You refreshes (e.g. after marking a
	// video watched in the feed); a later playback history edit or manual refresh still rebuilds.
	void ignoreCurrentHistoryEdit();
	void clearImported();
	// Removes only the imported watch history (keeps imported subscriptions and recommendations).
	void clearImportedHistory();
	// Removes one video from imported watch history; returns true if an entry was removed.
	bool removeImportedHistory(const std::string& videoId);
	// Call frequently from the UI loop. Stops the upload server when the Import screen is closed,
	// reads uploader status/preview files, merges imports, and drives recommendation refreshes.
	void poll(bool importScreenOpen, bool homeBrowsing);

private:
	bool mergeUploadLocked(const std::string& previewSubs, const std::string& previewHist, const std::string& message);
	void loadSubsLocked();
	void loadHistoryLocked();
	void loadRecsLocked();
	void loadHomeTopicsLocked();
	void loadSubFeedLocked();
	bool saveSubsLocked() const;
	bool saveHistoryLocked() const;
	void clearRecsLocked();
	void removePreviews();
	void readImportStatus();
	void runRecommendationTool(uint64_t gen);
	void startRecIfNeeded();

	mutable std::mutex m_;
	std::string appRoot_, stateDir_;
	std::vector<LocalSubInfo> subs_;
	std::vector<LocalHistoryInfo> hist_;
	std::vector<YtItem> recs_;
	std::vector<YtItem> subFeed_;
	std::vector<LocalHomeTopic> homeTopics_;
	long long recBuiltAt_ = 0;
	long long subFeedBuiltAt_ = 0;
	bool subFeedDurations_ = false;
	long long homeTopicsBuiltAt_ = 0;
	long long recAttemptAt_ = 0;
	long long ignoredHistoryMtime_ = 0;
	bool recBuilding_ = false;
	bool recWant_ = false, recWantForce_ = false;
	std::string recError_;
	bool stop_ = false;
	std::thread recThread_;
	std::atomic<pid_t> recChild_{0};
	std::atomic<uint64_t> recGen_{0};
	std::atomic<uint64_t> version_{0}, recVersion_{0}, uiVersion_{0};

	// importer upload helper process/status
	pid_t serverPid_ = -1;
	bool serverActive_ = false;
	std::string statusPath_;
	std::string importUrl_, importPhase_, importMessage_, lastImportMessage_;
	uint64_t importSeq_ = 0;
};
