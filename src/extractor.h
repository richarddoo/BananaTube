// BananaTube Phase 3 PoC — yt-dlp subprocess resolver.
#pragma once
#include <sys/types.h>
#include <string>

struct ResolvedMedia
{
	std::string videoId;
	std::string canonicalUrl;
	std::string title;
	std::string uploader;
	std::string videoUrl;
	std::string audioUrl;
	double duration = 0;
	bool live = false;
};

class Extractor
{
public:
	enum class Status { Idle, Running, Done, Failed };

	~Extractor();
	bool start(const std::string& canonicalUrl, const std::string& appRoot, int quality, std::string& err, int clientMode = 0,
	           const std::string& stateDir = std::string(), bool portrait = false, bool skipProbe = false,
	           bool allowNative = true);
	void cancel();
	void poll();
	Status status() const { return st; }
	const ResolvedMedia& media() const { return result; }
	const std::string& error() const { return errMsg; }
	// True when the fast resolver already verified both stream URLs (probe pair) before returning.
	bool urlsVerified() const { return urlsOk_; }
	// True when the native or Python fast resolver produced the result (not the yt-dlp fallback).
	bool usedFastResolver() const { return usingFast; }
	long long elapsedMs() const;
	long long lastRunMs() const { return lastElapsed; }
	pid_t childPid() const { return pid; }

private:
	void readPipes();
	void reap();
	void closeFds();
	void markFailed(const std::string& msg);
	void parseOutput();
	bool spawnFast(std::string& err);
	bool spawnYtDlp(std::string& err);

	Status st = Status::Idle;
	pid_t pid = -1;
	int outFd = -1, errFd = -1;
	std::string outBuf, errBuf;
	std::string errMsg;
	ResolvedMedia result;
	std::string currentUrl;
	std::string currentRoot;
	std::string currentStateDir;
	int currentQuality = 0;
	int currentClientMode = 0;
	bool currentPortrait = false;
	bool currentSkipProbe = false;
	bool usingFast = false;
	bool urlsOk_ = false;
	long long startedAt = 0, lastElapsed = 0;
	bool cancelled = false;
	long long cancelAt = 0;
	bool killSent = false;
	uint64_t nativeJob = 0;
};
