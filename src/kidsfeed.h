// BananaTube Kids home feed helper: anonymous curated-channel feeds + local Kids watch history.
// The helper (tools/import_tool.py) uses only the trusted channels and category buckets supplied by
// the app and returns video metadata; no account tokens/cookies are used.
#pragma once
#include "youtube.h"

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

struct KidsFeedBucket
{
	std::string label;
	std::vector<std::string> channels;
	std::vector<std::string> queries;
	bool searchOnly = false;
};

struct KidsFeedCategory
{
	std::string id;
	std::string name;
	std::vector<KidsFeedBucket> buckets;
};

class KidsFeedService
{
public:
	void init(const std::string& appRoot, const std::string& stateDir);
	void shutdown();
	void cancel();
	// Returns the request id; starts one helper process and cancels any previous one.
	uint64_t request(int level, const std::string& mode, const std::string& category,
	                 const std::vector<KidsFeedCategory>& categories, const std::vector<std::string>& allowed,
	                 long long nonce);
	// Call once per main-loop wake. Reaps the helper and reads the result when ready.
	void poll();
	uint64_t requestId() const { return reqId_; }
	uint64_t version() const { return version_; }
	uint64_t resultId() const { return resultId_; }
	const std::vector<YtItem>& resultItems() const { return items_; }
	const std::string& resultError() const { return error_; }

private:
	bool writeRequest(int level, const std::string& mode, const std::string& category,
	                  const std::vector<KidsFeedCategory>& categories, const std::vector<std::string>& allowed,
	                  long long nonce);
	bool spawn();
	void finish(int status);
	void fail(const std::string& msg);
	void removeTempFiles(bool removeLog);

	std::string appRoot_, stateDir_, reqPath_, outPath_, logPath_;
	pid_t pid_ = -1;
	uint64_t nextReq_ = 0, reqId_ = 0, resultId_ = 0, version_ = 0;
	long long startedMs_ = 0;
	std::vector<YtItem> items_;
	std::string error_;
};
