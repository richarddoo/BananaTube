// BananaTube Phase 3 PoC — libmpv controller.
// Options and rendering approach follow Banana Player's proven player setup (MIT, (c) 2026 tonywei92).
#include "player.h"
#include "common.h"
#include "http_stream.h"
#include <mpv/stream_cb.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
bool debugOn()
{
	static int v = -1;
	if (v < 0) v = getenv("BT_DEBUG") ? 1 : 0;
	return v == 1;
}

std::string readAudioRouteSig(const std::string& path)
{
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return std::string();
	std::string data;
	char buf[512];
	for (int i = 0; i < 8; i++)
	{
		size_t n = fread(buf, 1, sizeof buf, f);
		if (n > 0) data.append(buf, n);
		if (n < sizeof buf) break;
	}
	fclose(f);
	return data;
}

const char* audioRouteKind(const std::string& sig)
{
	if (sig.empty()) return "unknown";
	if (sig.find("bluealsa") != std::string::npos) return "bluetooth";
	if (sig.find("banana_eq") != std::string::npos) return "speakers";
	if (sig.find("hw:") != std::string::npos) return "wired headphones";
	return "default";
}

bool audioRouteHeadphones(const std::string& sig)
{
	const char* kind = audioRouteKind(sig);
	return strcmp(kind, "bluetooth") == 0 || strcmp(kind, "wired headphones") == 0;
}
}

bool Player::init(HttpStreams* http, void (*wakeup)(void*), void* wakeCtx, const char* logLevel)
{
	mpv = mpv_create();
	if (!mpv) return false;
	auto opt = [&](const char* k, const char* v) { mpv_set_option_string(mpv, k, v); };
	opt("config", "no");
	opt("vo", "libmpv");
	opt("hwdec", "no");
	opt("profile", "fast");
	opt("vd-lavc-threads", "0");
	opt("vd-lavc-fast", "yes");
	opt("vd-lavc-skiploopfilter", "nonref");
	opt("framedrop", "decoder+vo");
	opt("video-sync", "audio");
	opt("audio-client-name", "bananatube");
	opt("audio-channels", "stereo");
	opt("audio-stream-silence", "yes");
	opt("volume-max", "150");
	opt("panscan", "0.0");
	opt("input-default-bindings", "no");
	opt("input-vo-keyboard", "no");
	opt("osc", "no");
	opt("osd-level", "0");
	for (const char* o : {"ytdl", "load-scripts", "load-stats-overlay", "load-osd-console", "load-auto-profiles",
	                      "load-select", "load-commands", "load-context-menu", "load-positioning"})
		opt(o, "no");
	opt("sub-auto", "no");
	opt("idle", "yes");
	opt("keep-open", "no");
	opt("resume-playback", "no");
	opt("cache", "yes");
	opt("demuxer-max-bytes", "8MiB");
	opt("demuxer-max-back-bytes", "2MiB");
	opt("demuxer-readahead-secs", "10");
	opt("user-agent", "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36");
	mpv_request_log_messages(mpv, logLevel ? logLevel : "warn");
	if (mpv_initialize(mpv) < 0)
	{
		btLog("mpv: initialize failed");
		mpv_terminate_destroy(mpv);
		mpv = nullptr;
		return false;
	}
	if (http && !http->attach(mpv))
	{
		btLog("mpv: could not register bthttps stream protocol");
		mpv_terminate_destroy(mpv);
		mpv = nullptr;
		return false;
	}
	mpv_observe_property(mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
	mpv_observe_property(mpv, 0, "duration", MPV_FORMAT_DOUBLE);
	mpv_observe_property(mpv, 0, "pause", MPV_FORMAT_FLAG);
	mpv_observe_property(mpv, 0, "eof-reached", MPV_FORMAT_FLAG);
	mpv_observe_property(mpv, 0, "paused-for-cache", MPV_FORMAT_FLAG);
	mpv_observe_property(mpv, 0, "seeking", MPV_FORMAT_FLAG);
	mpv_observe_property(mpv, 0, "vo-drop-frame-count", MPV_FORMAT_INT64);
	mpv_observe_property(mpv, 0, "decoder-frame-drop-count", MPV_FORMAT_INT64);
	mpv_set_wakeup_callback(mpv, wakeup, wakeCtx);
	{
		double v = 0;
		if (mpv_get_property(mpv, "volume", MPV_FORMAT_DOUBLE, &v) >= 0) volumeVal = v;
		if (mpv_get_property(mpv, "speed", MPV_FORMAT_DOUBLE, &v) >= 0) speedVal = v;
	}
	setSpeed(1.0);
	{
		const char* rf = getenv("BT_ROUTE_FILE");
		audioRoutePath_ = (rf && *rf) ? rf : "/run/banana/asound.conf";
		audioRouteSig_ = readAudioRouteSig(audioRoutePath_);
		audioRouteReady_ = true;
		audioRouteNextMs_ = btNowMs() + 250;
		btLog("mpv: audio route %s (%s)", audioRouteKind(audioRouteSig_), audioRouteSig_.empty() ? "unavailable" : "watched");
	}
	btLog("mpv: initialized (%s)", mpvVersion().c_str());
	return true;
}

bool Player::reloadAudioOutput()
{
	if (!mpv) return false;
	int r = mpv_command_string(mpv, "ao-reload");
	if (r < 0)
	{
		btLog("mpv: ao-reload failed: %s", mpv_error_string(r));
		return false;
	}
	return true;
}

bool Player::pollAudioRoute(bool active)
{
	if (!audioRouteReady_ || audioRoutePath_.empty()) return false;
	long long now = btNowMs();
	if (now < audioRouteNextMs_) return false;
	audioRouteNextMs_ = now + 250;
	std::string sig = readAudioRouteSig(audioRoutePath_);
	if (sig == audioRouteSig_)
	{
		if (audioRouteRetryMs_ && active && now >= audioRouteRetryMs_)
		{
			if (reloadAudioOutput())
			{
				btLog("mpv: audio output reload retry succeeded (%s)", audioRouteKind(sig));
				audioRouteRetryMs_ = 0;
			}
			else audioRouteRetryMs_ = now + 1000;
		}
		return false;
	}
	std::string oldSig = audioRouteSig_;
	bool lostHeadphones = audioRouteHeadphones(oldSig);
	audioRouteSig_ = sig;
	const char* kind = audioRouteKind(sig);
	audioRouteRetryMs_ = 0;
	if (!active || !mpv)
	{
		if (debugOn()) btLog("mpv: audio route now %s", kind);
		return false;
	}
	if (lostHeadphones)
	{
		// Unplugging wired earphones or losing Bluetooth headphones switches the ALSA route away
		// from the disappeared device. Pause before reopening the output so sound never briefly
		// continues on the speakers.
		double posBefore = pos, mpvPos = 0;
		bool haveMpvPos = mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &mpvPos) >= 0;
		bool wasPaused = pausedFlag;
		if (!pausedFlag)
		{
			mpv_set_property_string(mpv, "pause", "yes");
			pausedFlag = true;
		}
		btLog("mpv: headphones disconnected (%s -> %s) at pos=%.3f mpv_pos=%s%.3f paused=%d - pausing playback",
		      audioRouteKind(oldSig), kind, posBefore, haveMpvPos ? "" : "?", haveMpvPos ? mpvPos : 0.0, wasPaused ? 1 : 0);
	}
	long long t0 = btNowMs();
	if (reloadAudioOutput())
	{
		btLog("mpv: audio route changed to %s - audio output reloaded (%lld ms)", kind, btNowMs() - t0);
	}
	else
	{
		audioRouteRetryMs_ = now + 1000;
		btLog("mpv: audio route changed to %s - audio reload failed, will retry", kind);
	}
	return lostHeadphones;
}

bool Player::setSpeed(double s)
{
	if (!mpv) return false;
	if (s < 0.25) s = 0.25;
	if (s > 4.0) s = 4.0;
	int r = mpv_set_property_string(mpv, "speed", std::to_string(s).c_str());
	if (r < 0) btLog("mpv: speed failed: %s", mpv_error_string(r));
	else speedVal = s;
	return r >= 0;
}

bool Player::adjustVolume(double delta)
{
	if (!mpv) return false;
	double v = volumeVal + delta;
	if (v < 0) v = 0;
	if (v > 150) v = 150;
	int r = mpv_set_property_string(mpv, "volume", std::to_string(v).c_str());
	if (r < 0) btLog("mpv: volume failed: %s", mpv_error_string(r));
	else volumeVal = v;
	return r >= 0;
}

bool Player::setAudioOnly(bool on)
{
	if (!mpv) return false;
	int r = mpv_set_property_string(mpv, "vid", on ? "no" : "auto");
	if (r < 0)
	{
		btLog("mpv: audio-only toggle failed: %s", mpv_error_string(r));
		return false;
	}
	audioOnlyVal = on;
	btLog("mpv: audio-only %s", on ? "ON (video track disabled)" : "OFF (video track restored)");
	return true;
}

bool Player::setFillMode(bool on)
{
	if (!mpv) return false;
	double v = on ? 1.0 : 0.0;
	int r = mpv_set_property(mpv, "panscan", MPV_FORMAT_DOUBLE, &v);
	if (r < 0) btLog("mpv: panscan %s failed: %s", on ? "Fill" : "Fit", mpv_error_string(r));
	else
	{
		fillModeVal = on;
		btLog("mpv: screen mode %s (panscan=%.1f)", on ? "Fill" : "Fit", v);
	}
	return r >= 0;
}

bool Player::setVisualizer(bool on)
{
	if (!mpv) return false;
	// Analyze the audio spectrum with lavfi showfreqs into a tiny video stream; the app samples it through
	// a small FBO and draws its own bright thumbnail-coloured mirrored pill-bar visualizer on the top panel.
	// One copy of the audio still goes straight to the audio output.
	static const char* const kVisualizerGraph =
		"[aid1]asplit=2[ao][a];"
		"[a]showfreqs=s=128x32:mode=bar:ascale=log:fscale=log:rate=30:win_size=2048:colors=white,format=yuv420p[vo]";
	int r = mpv_set_property_string(mpv, "lavfi-complex", on ? kVisualizerGraph : "");
	if (r < 0) btLog("mpv: visualizer %s failed: %s", on ? "on" : "off", mpv_error_string(r));
	else
	{
		visualizerVal = on;
		btLog("mpv: visualizer %s", on ? "on (spectrum analysis)" : "off");
	}
	return r >= 0;
}

bool Player::setVideoRotate(int deg)
{
	if (!mpv) return false;
	int d = ((deg % 360) + 360) % 360;
	if (d != 0 && d != 90 && d != 180 && d != 270) d = 0;
	std::string v = std::to_string(d);
	int r = mpv_set_property_string(mpv, "video-rotate", v.c_str());
	if (r < 0) btLog("mpv: video-rotate %d failed: %s", d, mpv_error_string(r));
	return r >= 0;
}

bool Player::setLoopFile(bool on)
{
	if (!mpv) return false;
	int r = mpv_set_property_string(mpv, "loop-file", on ? "inf" : "no");
	if (r < 0) btLog("mpv: loop-file failed: %s", mpv_error_string(r));
	return r >= 0;
}

std::string Player::mpvVersion() const
{
	if (!mpv) return "none";
	char* v = mpv_get_property_string(mpv, "mpv-version");
	if (!v) return "unknown";
	std::string s = v;
	mpv_free(v);
	return s;
}

bool Player::initRender(void* (*getProc)(void*, const char*), void* procCtx, void (*update)(void*), void* updCtx)
{
	if (!mpv) return false;
	mpv_opengl_init_params gl{getProc, procCtx};
	mpv_render_param params[] = {
		{MPV_RENDER_PARAM_API_TYPE, (void*)MPV_RENDER_API_TYPE_OPENGL},
		{MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
		{MPV_RENDER_PARAM_INVALID, nullptr},
	};
	if (mpv_render_context_create(&rc, mpv, params) < 0)
	{
		btLog("mpv: render context create failed");
		return false;
	}
	mpv_render_context_set_update_callback(rc, update, updCtx);
	mpv_set_property_string(mpv, "force-window", "yes");
	return true;
}

void Player::shutdown()
{
	if (rc)
	{
		mpv_render_context_free(rc);
		rc = nullptr;
	}
	if (mpv)
	{
		mpv_terminate_destroy(mpv);
		mpv = nullptr;
	}
}

bool Player::load(const std::string& videoUrl, const std::string& audioUrl)
{
	if (!mpv) return false;
	// Local prefetched Shorts files are absolute paths; URLs still use the bthttps Range wrapper.
	auto localPath = [](const std::string& u) { return !u.empty() && u[0] == '/'; };
	bool isLocal = localPath(videoUrl);
	std::string wrappedVideo = isLocal ? videoUrl : HttpStreams::wrap(videoUrl);
	std::string wrappedAudio = audioUrl.empty() ? "" : (localPath(audioUrl) ? audioUrl : HttpStreams::wrap(audioUrl));
	// drop any previous queued events
	events.clear();
	pos = 0;
	dur = 0;
	voDropCount = 0;
	decDropCount = 0;
	eofFlag = false;
	pausedForCache = false;
	seekingFlag = false;
	if (audioOnlyVal)
	{
		mpv_set_property_string(mpv, "vid", "auto");
		audioOnlyVal = false;
	}
	if (isLocal)
	{
		// Local prefetched files need no network cache/readahead; avoid filling an 8 MiB cache before starting.
		int rc1 = mpv_set_property_string(mpv, "cache", "no");
		int rc2 = mpv_set_property_string(mpv, "demuxer-readahead-secs", "0.3");
		if (debugOn()) btLog("mpv: local runtime options cache=%d readahead=%d", rc1, rc2);
	}
	else
	{
		mpv_set_property_string(mpv, "cache", "yes");
		mpv_set_property_string(mpv, "demuxer-readahead-secs", "10");
	}
	long long cmdStartMs = btNowMs();
	loadQueuedMs = cmdStartMs;
	// Attach external audio as a per-file option of loadfile so mpv opens it with the video and starts both
	// synchronized (a separate audio-add after FILE_LOADED started sound 0.4-1.2 s late).
	std::string loadOpts = wrappedAudio.empty() ? "" : ("audio-files-append=" + wrappedAudio);
	const char* argsWithOpts[] = {"loadfile", wrappedVideo.c_str(), "replace", "-1", loadOpts.c_str(), nullptr};
	int r = mpv_command(mpv, argsWithOpts);
	if (r < 0) btLog("mpv: loadfile failed: %s", mpv_error_string(r));
	if (debugOn()) btLog("mpv: loadfile local=%d video_len=%zu audio=%d opts_len=%zu -> %d cmd=%lld ms", isLocal ? 1 : 0, videoUrl.size(), audioUrl.empty() ? 0 : 1, loadOpts.size(), r, btNowMs() - cmdStartMs);
	return r >= 0;
}

void Player::setPaused(bool p)
{
	if (!mpv) return;
	bool changed = (pausedFlag != p);
	if (changed)
	{
		double mpvPos = 0;
		bool haveMpvPos = mpv_get_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &mpvPos) >= 0;
		btLog("mpv: %s at pos=%.3f mpv_pos=%s%.3f", p ? "pause" : "resume", pos, haveMpvPos ? "" : "?",
		      haveMpvPos ? mpvPos : 0.0);
	}
	mpv_set_property_string(mpv, "pause", p ? "yes" : "no");
	pausedFlag = p;
}

void Player::togglePause()
{
	setPaused(!pausedFlag);
}

bool Player::seekRelative(double sec)
{
	if (!mpv) return false;
	char v[48];
	snprintf(v, sizeof v, "%.3f", sec);
	const char* args[] = {"seek", v, "relative", nullptr};
	int r = mpv_command(mpv, args);
	if (r < 0) btLog("mpv: seek relative failed: %s", mpv_error_string(r));
	return r >= 0;
}

bool Player::seekAbsolute(double sec)
{
	if (!mpv) return false;
	if (sec < 0) sec = 0;
	char v[48];
	snprintf(v, sizeof v, "%.3f", sec);
	const char* args[] = {"seek", v, "absolute", nullptr};
	int r = mpv_command(mpv, args);
	if (r < 0) btLog("mpv: seek absolute failed: %s", mpv_error_string(r));
	return r >= 0;
}

void Player::stop()
{
	if (!mpv) return;
	const char* args[] = {"stop", nullptr};
	mpv_command(mpv, args);
	mpv_set_property_string(mpv, "vid", "auto");
	audioOnlyVal = false;
	pos = 0;
	eofFlag = false;
	pausedForCache = false;
	seekingFlag = false;
	pausedFlag = false;
}

Player::Event Player::takeEvent()
{
	if (events.empty()) return Event{};
	Event e = events.front();
	events.pop_front();
	return e;
}

void Player::pump()
{
	if (!mpv) return;
	long long pump0 = btNowMs();
	for (;;)
	{
		mpv_event* ev = mpv_wait_event(mpv, 0);
		if (!ev || ev->event_id == MPV_EVENT_NONE) break;
		switch (ev->event_id)
		{
		case MPV_EVENT_PROPERTY_CHANGE:
		{
			auto* p = (mpv_event_property*)ev->data;
			if (!p || !p->name || !p->data) break;
			if (strcmp(p->name, "time-pos") == 0 && p->format == MPV_FORMAT_DOUBLE)
			{
				double newPos = *(double*)p->data;
				if (std::isfinite(newPos))
				{
					if (pos > 0.05 && newPos < pos - 0.02 && !seekingFlag)
						btLog("mpv: time-pos moved backward %.3f -> %.3f (delta %+.3f, paused=%d, cache=%d)",
						      pos, newPos, newPos - pos, pausedFlag ? 1 : 0, pausedForCache ? 1 : 0);
					pos = newPos;
				}
			}
			else if (strcmp(p->name, "duration") == 0 && p->format == MPV_FORMAT_DOUBLE)
				dur = *(double*)p->data;
			else if (strcmp(p->name, "pause") == 0 && p->format == MPV_FORMAT_FLAG)
				pausedFlag = *(int*)p->data != 0;
			else if (strcmp(p->name, "eof-reached") == 0 && p->format == MPV_FORMAT_FLAG)
				eofFlag = *(int*)p->data != 0;
			else if (strcmp(p->name, "paused-for-cache") == 0 && p->format == MPV_FORMAT_FLAG)
				pausedForCache = *(int*)p->data != 0;
			else if (strcmp(p->name, "seeking") == 0 && p->format == MPV_FORMAT_FLAG)
				seekingFlag = *(int*)p->data != 0;
			else if (strcmp(p->name, "vo-drop-frame-count") == 0 && p->format == MPV_FORMAT_INT64)
				voDropCount = *(int64_t*)p->data;
			else if (strcmp(p->name, "decoder-frame-drop-count") == 0 && p->format == MPV_FORMAT_INT64)
				decDropCount = *(int64_t*)p->data;
			break;
		}
		case MPV_EVENT_LOG_MESSAGE:
		{
			auto* m = (mpv_event_log_message*)ev->data;
			if (m && m->prefix && m->text)
			{
				std::string text = m->text;
				while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
				if (debugOn())
					btLog("mpv[+%lld ms][%s/%s]: %s", loadQueuedMs ? btNowMs() - loadQueuedMs : 0, m->prefix ? m->prefix : "?",
					      m->level ? m->level : "?", text.c_str());
				else if (m->level && strcmp(m->level, "info") != 0)
					btLog("mpv[%s/%s]: %s", m->prefix, m->level ? m->level : "?", text.c_str());
			}
			break;
		}
		case MPV_EVENT_FILE_LOADED:
			if (debugOn()) btLog("mpv: FILE_LOADED at +%lld ms", btNowMs() - loadQueuedMs);
			events.push_back(Event{Event::FileLoaded, {}});
			break;
		case MPV_EVENT_END_FILE:
		{
			auto* ef = (mpv_event_end_file*)ev->data;
			if (!ef) break;
			if (ef->reason == MPV_END_FILE_REASON_EOF)
				events.push_back(Event{Event::EndEof, {}});
			else if (ef->reason == MPV_END_FILE_REASON_STOP)
				events.push_back(Event{Event::EndStop, {}});
			else if (ef->reason == MPV_END_FILE_REASON_ERROR)
				events.push_back(Event{Event::EndError, mpv_error_string(ef->error)});
			else if (ef->reason == MPV_END_FILE_REASON_QUIT)
				events.push_back(Event{Event::EndStop, "quit"});
			break;
		}
		default:
			break;
		}
	}
	if (debugOn() && btNowMs() - pump0 > 20) btLog("mpv: pump took %lld ms", btNowMs() - pump0);
}

bool Player::frameDue()
{
	return rc && (mpv_render_context_update(rc) & MPV_RENDER_UPDATE_FRAME);
}

int Player::renderFrame(int w, int h, bool block)
{
	return renderFrameToFbo(0, w, h, block);
}

int Player::renderFrameToFbo(unsigned int fbo, int w, int h, bool block)
{
	if (!rc) return -1;
	mpv_opengl_fbo fboParam{(int)fbo, w, h, 0};
	int flip = 1;
	int skipping = 0;
	int blockMode = block ? 1 : 0;
	mpv_render_param params[] = {
		{MPV_RENDER_PARAM_OPENGL_FBO, &fboParam},
		{MPV_RENDER_PARAM_FLIP_Y, &flip},
		{MPV_RENDER_PARAM_SKIP_RENDERING, &skipping},
		{MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &blockMode},
		{MPV_RENDER_PARAM_INVALID, nullptr},
	};
	return mpv_render_context_render(rc, params);
}

void Player::reportSwap()
{
	if (rc) mpv_render_context_report_swap(rc);
}
