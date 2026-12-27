// BananaTube Phase 3 PoC — libmpv controller (adapted from Banana Player patterns, MIT).
#pragma once
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>
#include <cstdint>
#include <deque>
#include <string>

class HttpStreams;

class Player
{
public:
	struct Event
	{
		enum Kind { None, FileLoaded, EndEof, EndError, EndStop } kind = None;
		std::string error;
	};

	bool init(HttpStreams* http, void (*wakeup)(void*), void* wakeCtx, const char* logLevel = "warn");
	bool initRender(void* (*getProc)(void*, const char*), void* procCtx, void (*update)(void*), void* updCtx);
	void shutdown();

	bool load(const std::string& videoUrl, const std::string& audioUrl);
	void setPaused(bool p);
	void togglePause();
	bool seekRelative(double sec);
	bool seekAbsolute(double sec);
	void stop();
	bool setSpeed(double s);
	double speed() const { return speedVal; }
	bool adjustVolume(double delta);
	double volume() const { return volumeVal; }
	bool setAudioOnly(bool on);
	bool audioOnly() const { return audioOnlyVal; }
	// Reopen the ALSA audio output so route changes (Bluetooth earbuds connect/disconnect, wired jack,
	// speaker EQ) take effect while playback continues.
	bool reloadAudioOutput();
	// Reopens the output on route changes; returns true (and pauses playback) when the previous
	// route was wired or Bluetooth headphones and that device went away.
	bool pollAudioRoute(bool active);
	// Screen fit (letterbox, default) vs fill (zoom/crop to remove black bars) for normal video.
	bool setFillMode(bool on);
	bool fillMode() const { return fillModeVal; }
	// Spectrum analysis visualizer for audio-only Music playback (mpv lavfi-complex).
	bool setVisualizer(bool on);
	bool visualizer() const { return visualizerVal; }
	// Shorts mode helpers: rotate the rendered video clockwise and loop the current file.
	bool setVideoRotate(int deg);
	bool setLoopFile(bool on);

	void pump();
	Event takeEvent();
	bool frameDue();
	int renderFrame(int w, int h, bool block = true);
	int renderFrameToFbo(unsigned int fbo, int w, int h, bool block = true);
	void reportSwap();

	double position() const { return pos; }
	double duration() const { return dur; }
	bool paused() const { return pausedFlag; }
	bool buffering() const { return pausedForCache; }
	bool seeking() const { return seekingFlag; }
	bool eofReached() const { return eofFlag; }
	int64_t voDrops() const { return voDropCount; }
	int64_t decDrops() const { return decDropCount; }
	std::string mpvVersion() const;

private:
	mpv_handle* mpv = nullptr;
	mpv_render_context* rc = nullptr;
	long long loadQueuedMs = 0;
	std::deque<Event> events;
	double pos = 0, dur = 0;
	bool pausedFlag = false, eofFlag = false, pausedForCache = false, seekingFlag = false;
	int64_t voDropCount = 0, decDropCount = 0;
	double speedVal = 1.0, volumeVal = 100.0;
	bool audioOnlyVal = false;
	bool fillModeVal = false;
	bool visualizerVal = false;
	std::string audioRoutePath_, audioRouteSig_;
	bool audioRouteReady_ = false;
	long long audioRouteNextMs_ = 0, audioRouteRetryMs_ = 0;
};
