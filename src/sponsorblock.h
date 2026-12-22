// BananaTube Phase 4 - SponsorBlock read-only client, disk cache and skip engine.
// Original implementation; SponsorBlock API/data are CC BY-NC-SA 4.0 (https://sponsor.ajay.app).
// No SponsorBlock extension code is reused (that project is GPL-3.0-or-later).
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

constexpr int SB_CAT_COUNT = 7;
extern const char* const kSbCatNames[SB_CAT_COUNT];
extern const char* const kSbCatKeys[SB_CAT_COUNT];

struct SbSegment
{
	double start = 0, end = 0;
	std::string uuid;
	int cat = 0;
};

class SponsorBlockService
{
public:
	enum Status { Idle = 0, Fetching = 1, Ready = 2, Empty = 3, Failed = 4 };

	SponsorBlockService();
	~SponsorBlockService();

	// Start (or reuse) the lookup for a video. Cache hits finish synchronously.
	void request(const std::string& videoId, const std::string& stateDir);
	void shutdown();

	Status status() const { return (Status)status_.load(); }
	std::string currentVideoId() const;
	std::string error() const;
	bool fromCache() const { return fromCache_.load(); }
	uint64_t version() const { return version_.load(); }
	std::vector<SbSegment> segmentsCopy() const;

	// Exposed for the autotest log / diagnostics.
	static std::string hashPrefix(const std::string& videoId, int hexChars = 8);
	static std::string cacheFilePath(const std::string& stateDir, const std::string& videoId);

private:
	void workerLoop();
	int fetchNetwork(const std::string& videoId, uint64_t gen, std::string& err, std::vector<SbSegment>& out);
	bool loadCacheFile(const std::string& path, long long now, bool& none, std::vector<SbSegment>& out) const;
	void writeCacheFile(const std::string& path, const std::vector<SbSegment>& segs) const;
	void trimCache(const std::string& dir, long long now, const std::string& keep) const;
	void publish(uint64_t gen, Status st, std::vector<SbSegment>&& segs, const std::string& err, bool cached);

	std::thread worker_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false;
	bool hasJob_ = false;
	std::string jobVideo_;
	std::string jobDir_;
	uint64_t jobGen_ = 0;
	std::atomic<uint64_t> cancelGen_{0};

	std::string curVideo_;
	std::string error_;
	std::vector<SbSegment> segments_;
	std::atomic<int> status_{Idle};
	std::atomic<bool> fromCache_{false};
	std::atomic<uint64_t> version_{0};

	std::string lastFailVideo_;
	long long lastFailAt_ = 0;
};

struct SbProposal
{
	int range = -1;
	double seekTo = 0;
	double start = 0, end = 0;
	std::string toast;
};

struct SbRange
{
	double start = 0, end = 0;
	uint32_t catMask = 0;
	int firstCat = 0;
	bool skipped = false;
	bool suppressed = false;
	std::vector<std::string> uuids;
};

class SkipEngine
{
public:
	void clearVideo(bool enabledForVideo);
	void loadSegments(const std::vector<SbSegment>& segs);
	void setMaster(bool on);
	bool master() const { return master_; }
	void setVideoEnabled(bool on);
	bool videoEnabled() const { return videoEnabled_; }
	bool active() const { return master_ && videoEnabled_; }
	void setCategoryMask(uint32_t mask);
	uint32_t categoryMask() const { return catMask_; }

	bool poll(double pos, double dur, bool paused, bool buffering, bool seeking, long long nowMs, SbProposal& out);
	void commit(const SbProposal& p, bool seekOk, long long nowMs);
	bool undo(double& outSeek, std::string& outToast);
	void onUserSeek(double target, long long nowMs);

	int rawSegmentCount() const { return (int)raw_.size(); }
	int rangeCount() const { return (int)ranges_.size(); }
	int skippedCount() const { return skippedCount_; }
	bool hasUndo() const { return lastSkipRange_ >= 0 && lastSkipRange_ < (int)ranges_.size(); }
	const std::vector<SbRange>& ranges() const { return ranges_; }

private:
	void rebuild();

	std::vector<SbSegment> raw_;
	std::vector<SbRange> ranges_;
	uint32_t catMask_ = (1u << SB_CAT_COUNT) - 1;
	bool master_ = true;
	bool videoEnabled_ = true;
	int skippedCount_ = 0;
	int lastSkipRange_ = -1;
	long long lastSkipAtMs_ = 0;
};
