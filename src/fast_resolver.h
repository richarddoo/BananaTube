// Native in-process anonymous YouTube stream resolver (visionOS / iOS producer clients).
// Mirrors packaging/extract_fast.py for the supported avc1 + mp4a case and runs on one persistent
// worker thread so the HTTPS connection/DNS cache is reused between playback starts.
#pragma once
#include "extractor.h"
#include <cstdint>
#include <string>

struct FastResolveOutcome
{
	bool ok = false;
	bool cancelled = false;
	bool probed = false;
	ResolvedMedia media;
	std::string error;
	long long elapsedMs = 0;
};

// Queue a resolve job. Returns a unique nonzero job id.
uint64_t fastResolverSubmit(const std::string& videoId, int quality, const std::string& stateDir, bool portrait, bool skipProbe);
void fastResolverCancel(uint64_t jobId);
// Returns true once the job has completed; consumes the result for that job id.
bool fastResolverPoll(uint64_t jobId, FastResolveOutcome& out);
// Stops the background worker during application shutdown.
void fastResolverShutdown();
