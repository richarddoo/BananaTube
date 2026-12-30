// BananaTube local profile: imported YouTube subscriptions/history, optional signed-in account
// subscription/history sync (TVHTML5 via GoogleAuthService), and anonymous For You recommendations.
// All profile data and recommendations live only in the state folder; the Python recommendation
// helper never receives account tokens or cookies.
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

class GoogleAuthService;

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

struct LocalBlockedChannel
{
	std::string channelId;
	std::string title;
};

struct LocalBlockedTopic
{
	std::string keyword;
};

class LocalProfileService
{
public:
	LocalProfileService();
	~LocalProfileService();
	void init(const std::string& appRoot, const std::string& stateDir);
	void shutdown();
	void setAuth(GoogleAuthService* auth);
	// Called on sign-in transitions. Signing out removes account-synced profile files and rebuilds
	// any recommendation cache without account-derived signals.
	void setSignedIn(bool signedIn);
	bool signedIn() const;
	// Refreshes account subscriptions/history in the background when signed in (TVHTML5, own
	// worker). force restarts a requested sync when idle; an active sync always fetches fresh data.
	void requestAccountSync(bool force);
	// Kids mode pauses account network sync without deleting the local account profile/cache.
	void setAccountSyncPaused(bool paused);
	// Removes account watch history after YouTube confirms Clear history (and schedules a rebuild).
	void clearAccountHistory();
	// Drops one removed account-history entry from the local account profile without a rebuild.
	void forgetAccountHistoryItem(const std::string& videoId);

	bool hasData() const;
	size_t topicsCount() const;
	std::vector<LocalSubInfo> subscriptions() const;
	bool isSubscribed(const std::string& channelId) const;
	bool toggleSubscription(const std::string& channelId, const std::string& title);
	// Signed-in account subscription state synced from account_subs.tsv / account sync.
	bool isAccountSubscribed(const std::string& channelId) const;
	void setAccountSubscription(const std::string& channelId, const std::string& title, bool subscribe);
	bool accountSubscriptionBusy() const;
	uint64_t accountSubscriptionVersion() const { return subVersion_.load(); }
	std::string accountSubscriptionNotice() const;
	bool accountSubscriptionNoticeOk() const;
	// App-wide local channel block list (blocked_channels.tsv); hides the channel from Home, feeds,
	// search and related lists.
	std::vector<LocalBlockedChannel> blockedChannels() const;
	bool isChannelBlocked(const std::string& channelId) const;
	void setChannelBlocked(const std::string& channelId, const std::string& title, bool blocked);
	// App-wide local topic block list (blocked_topics.tsv); hides related videos, channels and
	// search results. Returns true when the list changed.
	std::vector<LocalBlockedTopic> blockedTopics() const;
	bool setTopicBlocked(const std::string& keyword, bool blocked);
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

	// force rebuilds even if the current cache looks fresh; fresh also bypasses the helper's
	// upload/watch-next caches and fetches new data (manual Home/Subscriptions refresh).
	void refreshRecommendations(bool force, bool fresh = false);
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
	enum AccountSyncPhase { ACCT_IDLE = 0, ACCT_CHANNELS = 1, ACCT_HISTORY = 2 };

	bool mergeUploadLocked(const std::string& previewSubs, const std::string& previewHist, const std::string& message);
	void loadSubsLocked();
	void loadHistoryLocked();
	void loadAccountDataLocked();
	void loadBlockedLocked();
	void saveBlockedLocked() const;
	void loadBlockedTopicsLocked();
	void saveBlockedTopicsLocked() const;
	bool isAccountSubscribedLocked(const std::string& channelId) const;
	void pollAccountSubscription();
	bool hasProfileInputsLocked() const;
	bool accountFilesNewerThanRecLocked() const;
	void clearAccountFilesLocked();
	void loadRecsLocked();
	void loadHomeTopicsLocked();
	void loadSubFeedLocked();
	bool saveSubsLocked() const;
	bool saveHistoryLocked() const;
	void clearRecsLocked();
	void requestBuildRestartLocked(bool fresh = false);
	void removePreviews();
	void readImportStatus();
	void runRecommendationTool(uint64_t gen, bool accountMode, bool fresh);
	void startRecIfNeeded();
	void pollAccountSync();
	void finishAccountSyncLocked();
	void cancelAccountSyncLocked();

	mutable std::mutex m_;
	std::string appRoot_, stateDir_;
	std::vector<LocalSubInfo> subs_;
	std::vector<LocalSubInfo> accountSubs_;
	std::vector<LocalHistoryInfo> hist_;
	std::vector<LocalBlockedChannel> blocked_;
	std::vector<LocalBlockedTopic> blockedTopics_;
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
	bool recWant_ = false, recWantForce_ = false, recWantFresh_ = false;
	std::string recError_;
	bool stop_ = false;
	std::thread recThread_;
	std::atomic<pid_t> recChild_{0};
	std::atomic<uint64_t> recGen_{0};
	std::atomic<uint64_t> version_{0}, recVersion_{0}, uiVersion_{0};
	bool accountSubBusy_ = false;
	uint64_t accountSubReqId_ = 0;
	std::string accountSubChannelId_, accountSubTitle_;
	bool accountSubWanted_ = false;
	std::string accountSubNotice_;
	bool accountSubNoticeOk_ = false;
	std::atomic<uint64_t> subVersion_{0};

	// Signed-in account profile sync (subscriptions + recent watch history) and local cache.
	GoogleAuthService* auth_ = nullptr;
	YouTubeService accountYt_;
	bool signedIn_ = false;
	bool syncPaused_ = false;
	size_t accountSubsCount_ = 0, accountHistCount_ = 0;
	bool syncActive_ = false, syncWant_ = false, syncWantForce_ = false;
	bool syncWantFresh_ = false, syncFresh_ = false;
	AccountSyncPhase syncPhase_ = ACCT_IDLE;
	uint64_t syncReqId_ = 0;
	int syncPages_ = 0;
	long long syncStartMs_ = 0;
	bool syncChannelsOk_ = false, syncHistoryOk_ = false;
	std::vector<LocalSubInfo> syncSubs_;
	std::vector<LocalHistoryInfo> syncHist_;

	// importer upload helper process/status
	pid_t serverPid_ = -1;
	bool serverActive_ = false;
	std::string statusPath_;
	std::string importUrl_, importPhase_, importMessage_, lastImportMessage_;
	uint64_t importSeq_ = 0;
};
