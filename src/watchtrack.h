// BananaTube Phase 6+ - reports playback progress to the signed-in YouTube account's watch history
// via TVHTML5 player playbackTracking URLs (so For You recommendations learn from what is watched).
// Opt-in: only active while signed in and history_sync is enabled; no browser cookies are used.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

class GoogleAuthService;

class WatchTrackService
{
public:
	WatchTrackService();
	~WatchTrackService();

	void init(GoogleAuthService* auth);
	void shutdown();

	// Begin tracking a playback (main thread). position/length in seconds.
	void begin(const std::string& videoId, double position, double length);
	// Periodic progress sample while the player is on this video.
	void progress(double position, bool playing);
	// User seek: next reported stretch starts here.
	void seeked(double position);
	// Final report and end the current tracking session.
	void finish(double position);
	// Abandon tracking immediately (sign-out / privacy toggle): drops queued reports.
	void cancel();

private:
	struct Tracker
	{
		bool valid = false;
		std::string videoId, playbackUrl, watchtimeUrl, cpn;
		double len = 0;
	};
	struct Job
	{
		enum Kind { Begin, Report } kind = Report;
		uint64_t session = 0;
		std::string videoId;
		double position = 0, length = 0;
		double cmt = 0, st = 0, rt = 0, len = 0;
		bool playing = true, last = false;
	};

	void workerLoop();
	void processBegin(const Job& job);
	void processReport(const Job& job);
	bool fetchPlayerTracking(const std::string& token, const Job& job, Tracker& t);
	void sendPing(const std::string& token, const Tracker& t, const std::string& base, double rt,
	              const std::string& extraFields, const std::string& state);
	bool httpPostJson(const std::string& url, const std::string& body, const std::string& bearer, std::string& response, long& code, std::string& err);
	int httpGet(const std::string& url, const std::string& bearer, const std::string& referer);
	void enqueueReport(double position, bool playing, bool last);
	void enqueue(const Job& j);

	GoogleAuthService* auth_ = nullptr;
	std::thread worker_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	std::deque<Job> jobs_;
	bool stop_ = false;

	// Worker-owned current tracker.
	Tracker cur_;
	uint64_t curSession_ = 0;

	// Main-thread session state.
	uint64_t session_ = 0;
	uint64_t activeSession_ = 0;
	std::atomic<uint64_t> liveSession_{0};
	bool active_ = false;
	double startedAt_ = 0, lastReportAt_ = 0, from_ = 0, len_ = 0;
	int pings_ = 0;
	bool playing_ = true;
};
