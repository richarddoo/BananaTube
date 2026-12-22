// BananaTube Phase 3 PoC — HTTPS stream callback for libmpv via system libcurl.
// Registers mpv protocol "bthttps": bthttps://<base64url(https://...)>
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct mpv_handle;
struct mpv_stream_cb_info;

class HttpStreams
{
public:
	struct Stream;
	HttpStreams();
	~HttpStreams();
	bool attach(mpv_handle* mpv);
	static std::string wrap(const std::string& realUrl);
	std::string takeLastError();
	void setLastError(const std::string& e);
	void noteError(const std::string& e) { setLastError(e); errSeq_.fetch_add(1, std::memory_order_relaxed); }
	void noteAuthError(const std::string& e) { setLastError(e); errSeq_.fetch_add(1, std::memory_order_relaxed); authErrSeq_.fetch_add(1, std::memory_order_relaxed); }
	uint64_t errorSeq() const { return errSeq_.load(std::memory_order_relaxed); }
	uint64_t authErrorSeq() const { return authErrSeq_.load(std::memory_order_relaxed); }
	// Quick preflight of an extracted media URL: some googlevideo URLs only serve the first ~1 MiB and return
	// HTTP 403 beyond it. Probes a small read near 2 MiB (outside that range) before playback starts.
	enum ProbeResult { ProbeOk = 0, ProbeDenied = 1, ProbeError = 2 };
	ProbeResult probeUrl(const std::string& url);
	static int openCb(void* self, char* uri, mpv_stream_cb_info* info);

private:
	static int64_t readCb(void* cookie, char* buf, uint64_t n);
	static int64_t seekCb(void* cookie, int64_t offset);
	static int64_t sizeCb(void* cookie);
	static void closeCb(void* cookie);
	static void cancelCb(void* cookie);
	bool fetchChunk(Stream* s, int64_t offset);

	std::mutex errLock;
	std::string lastError;
	std::atomic<uint64_t> errSeq_{0};
	std::atomic<uint64_t> authErrSeq_{0};
};
