// BananaTube Phase 5 - thumbnail fetcher/cache (libcurl + SDL2_image), decoded off the UI thread.
#pragma once
#include <SDL.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ThumbImage
{
	int w = 0, h = 0;
	std::vector<uint8_t> rgba;
	bool ok() const { return w > 0 && h > 0 && rgba.size() == (size_t)w * h * 4; }
};

class Thumbs
{
public:
	bool init(const std::string& stateDir);
	void shutdown();
	// Wraps one bottom-panel draw pass so visible thumbnail requests are prioritized and
	// stale queued requests from rows scrolled out of view are dropped.
	void beginFrame();
	void endFrame();
	void ensureSmall(const std::string& videoId);
	void ensureBig(const std::string& videoId);
	// Channel avatars are square images keyed by channel ID. url may be empty; the worker then resolves
	// the channel's avatar URL from public YouTube metadata and caches it on disk.
	void ensureAvatar(const std::string& channelId, const std::string& url = "");
	void poll(SDL_Renderer* ren);
	// Returns a texture (owned by Thumbs) or nullptr if not ready.
	SDL_Texture* smallTexture(const std::string& videoId, SDL_Renderer* ren);
	SDL_Texture* bigTexture(const std::string& videoId, SDL_Renderer* ren);
	SDL_Texture* avatarTexture(const std::string& channelId, SDL_Renderer* ren);
	const ThumbImage* bigImage(const std::string& videoId) const;
	const ThumbImage* smallImage(const std::string& videoId) const;
	void destroyTextures(SDL_Renderer* ren);
	// Free video small thumbnails (RAM + GPU textures) while keeping avatars/big art; used when Up next closes.
	void releaseSmall(SDL_Renderer* ren);
	uint64_t version() const { return version_; }
	bool ready(const std::string& videoId) const;
	std::string cacheDir() const { return dir_; }

private:
	struct Job
	{
		std::string id;
		bool wantSmall = false, wantBig = false, avatar = false;
		std::string url;
		uint64_t smallGen = 0;
		uint64_t frame = 0, order = 0;
	};
	struct Result
	{
		std::string id;
		bool smallTried = false, smallOk = false, bigTried = false, bigOk = false;
		bool avatar = false;
		uint64_t smallGen = 0;
		ThumbImage small, big;
	};
	struct Entry
	{
		ThumbImage small, big;
		bool smallTried = false, bigTried = false;
		SDL_Texture* smallTex = nullptr;
		SDL_Texture* bigTex = nullptr;
		uint64_t smallStamp = 0;
		uint64_t bigStamp = 0;
	};

	void workerLoop(int index);
	void enqueue(const std::string& id, bool wantSmall, bool wantBig, uint64_t frame = 0,
	             uint64_t order = 0);
	bool loadOrFetch(const std::string& id, bool big, ThumbImage& out, std::string& how);
	bool loadOrFetchAvatar(const std::string& channelId, const std::string& url, ThumbImage& out, std::string& how);
	bool fetchUrl(const std::string& url, std::string& bytes, const char*& err,
	              const std::string& postBody = std::string(), bool tvJson = false);
	bool decodeScaled(const std::string& bytes, int tw, int th, ThumbImage& out);
	std::string smallPath(const std::string& id) const;
	std::string bigPath(const std::string& id) const;
	std::string avatarPath(const std::string& channelId) const;
	std::string avatarUrlPath(const std::string& channelId) const;

	std::string dir_;
	std::mutex m_;
	std::condition_variable cv_;
	bool stop_ = false;
	std::vector<Job> jobs_;
	std::vector<Result> results_;
	std::vector<std::thread> workers_;
	bool imgInited_ = false;
	bool frameActive_ = false;
	uint64_t frameSeq_ = 0, frameOrder_ = 0;

	std::unordered_map<std::string, Entry> entries_;
	std::unordered_set<std::string> smallPending_, bigPending_;
	std::unordered_set<std::string> smallFailed_, bigFailed_;
	uint64_t smallGen_ = 0;
	std::atomic<bool> cancel_{false};
	uint64_t version_ = 0;
	uint64_t smallCounter_ = 0;
	uint64_t bigCounter_ = 0;
};
