// BananaTube Phase 3 PoC — yt-dlp subprocess resolver (posix_spawn, nonblocking pipes).
#include "extractor.h"
#include "fast_resolver.h"
#include "common.h"
#include "json_min.h"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {
constexpr size_t MAX_OUT = 8 * 1024 * 1024;
constexpr size_t MAX_ERR = 8 * 1024;
constexpr long long TIMEOUT_MS = 120000;

std::string formatSelector(int quality, bool portrait = false)
{
	if (portrait)
	{
		// Vertical Shorts: cap height at the lightweight portrait tiers (360p ~640, 480p ~854) so the software
		// decoder never ends up with 720p/1080p vertical renditions on fallback extraction.
		const char* maxH = quality >= 480 ? "854" : "640";
		return std::string("bv*[vcodec^=avc1][ext=mp4][protocol^=https][height<=") + maxH + "]+ba[ext=m4a][protocol^=https]/" +
		       "b[ext=mp4][vcodec^=avc1][acodec!=none][protocol^=https][height<=" + maxH + "]/" +
		       "b[ext=mp4][protocol^=https][height<=" + maxH + "]+ba[ext=m4a][protocol^=https]/" +
		       "b[ext=mp4][protocol^=https]";
	}
	// visionos-only adaptive streams avoid the slow QuickJS JS-challenge solve on the A55; muxed format 18 is only
	// a fallback if adaptive is unavailable. Android VR streams are not used (googlevideo 403s them).
	// 720p stays H.264 + AAC (no VP9/AV1) so the A55's software decoder remains the guardrail.
	if (quality >= 720)
		return "bv*[height<=720][vcodec^=avc1][ext=mp4][protocol^=https]+ba[ext=m4a][protocol^=https]/"
		       "b[ext=mp4][height<=720][vcodec^=avc1][acodec!=none][protocol^=https]/"
		       "b[ext=mp4][height<=720][protocol^=https]/18";
	if (quality >= 480)
		return "bv*[height<=480][vcodec^=avc1][ext=mp4][protocol^=https]+ba[ext=m4a][protocol^=https]/"
		       "b[ext=mp4][height<=480][vcodec^=avc1][acodec!=none][protocol^=https]/"
		       "b[ext=mp4][height<=480][protocol^=https]/18/b";
	return "bv*[height<=360][vcodec^=avc1][ext=mp4][protocol^=https]+ba[ext=m4a][protocol^=https]/"
	       "18/b[ext=mp4][height<=360][vcodec^=avc1][acodec!=none][protocol^=https]/"
	       "b[ext=mp4][height<=360][protocol^=https]";
}

struct Spawned
{
	pid_t pid = -1;
	int outFd = -1;
	int errFd = -1;
};

std::string videoIdFromCanonical(const std::string& url)
{
	size_t p = url.find("v=");
	if (p == std::string::npos) return "";
	p += 2;
	size_t e = url.find('&', p);
	std::string id = url.substr(p, e == std::string::npos ? std::string::npos : e - p);
	return btValidVideoId(id) ? id : std::string();
}

bool spawnProcess(const std::vector<std::string>& args, Spawned& sp, std::string& err)
{
	if (args.empty()) { err = "empty command"; return false; }
	int outp[2], errp[2];
	if (pipe(outp) != 0) { err = "pipe failed"; return false; }
	if (pipe(errp) != 0) { close(outp[0]); close(outp[1]); err = "pipe failed"; return false; }

	std::vector<char*> argv;
	for (const auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(nullptr);

	// environment: inherit, force SSL_CERT_FILE to the system CA bundle (Python finds 0 certs otherwise)
	std::vector<std::string> envs;
	envs.push_back("SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt");
	envs.push_back("PYTHONDONTWRITEBYTECODE=1");
	envs.push_back("PYTHONIOENCODING=utf-8");
	if (environ)
	{
		for (char** e = environ; *e; e++)
		{
			if (strncmp(*e, "SSL_CERT_FILE=", 14) == 0 || strncmp(*e, "PYTHONDONTWRITEBYTECODE=", 24) == 0 ||
			    strncmp(*e, "PYTHONIOENCODING=", 17) == 0)
				continue;
			envs.push_back(*e);
		}
	}
	std::vector<char*> envp;
	for (auto& e : envs) envp.push_back((char*)e.c_str());
	envp.push_back(nullptr);

	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, outp[1], STDOUT_FILENO);
	posix_spawn_file_actions_adddup2(&fa, errp[1], STDERR_FILENO);
	posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addclose(&fa, outp[0]);
	posix_spawn_file_actions_addclose(&fa, errp[0]);
	posix_spawn_file_actions_addclose(&fa, outp[1]);
	posix_spawn_file_actions_addclose(&fa, errp[1]);

	int rc = posix_spawn(&sp.pid, args[0].c_str(), &fa, nullptr, argv.data(), envp.data());
	posix_spawn_file_actions_destroy(&fa);
	close(outp[1]);
	close(errp[1]);
	if (rc != 0)
	{
		close(outp[0]);
		close(errp[0]);
		sp.pid = -1;
		err = std::string("spawn failed: ") + strerror(rc);
		return false;
	}
	sp.outFd = outp[0];
	sp.errFd = errp[0];
	fcntl(sp.outFd, F_SETFL, fcntl(sp.outFd, F_GETFL) | O_NONBLOCK);
	fcntl(sp.errFd, F_SETFL, fcntl(sp.errFd, F_GETFL) | O_NONBLOCK);
	return true;
}
}

Extractor::~Extractor()
{
	if (nativeJob)
	{
		fastResolverCancel(nativeJob);
		nativeJob = 0;
	}
}

long long Extractor::elapsedMs() const
{
	return st == Status::Running ? btNowMs() - startedAt : lastElapsed;
}

void Extractor::closeFds()
{
	if (outFd >= 0) { close(outFd); outFd = -1; }
	if (errFd >= 0) { close(errFd); errFd = -1; }
}

void Extractor::markFailed(const std::string& msg)
{
	errMsg = msg;
	st = Status::Failed;
	lastElapsed = btNowMs() - startedAt;
	closeFds();
	pid = -1;
}

bool Extractor::spawnFast(std::string& err)
{
	std::string vid = videoIdFromCanonical(currentUrl);
	if (vid.empty()) return false;
	std::string script = currentRoot + "/tools/extract_fast.py";
	if (access(script.c_str(), R_OK) != 0) return false;
	std::vector<std::string> args = {
		"/usr/bin/python3", "-B", script, vid, std::to_string(currentQuality), currentStateDir
	};
	if (currentPortrait) args.push_back("portrait");
	if (currentSkipProbe) args.push_back("noprobe");
	Spawned sp;
	if (!spawnProcess(args, sp, err)) return false;
	pid = sp.pid;
	outFd = sp.outFd;
	errFd = sp.errFd;
	usingFast = true;
	if (getenv("BT_DEBUG")) btLog("extractor: spawned fast resolver pid=%d quality=%d", (int)pid, currentQuality);
	return true;
}

bool Extractor::spawnYtDlp(std::string& err)
{
	usingFast = false;
	std::string ytdlp = currentRoot + "/tools/yt-dlp";
	std::string qjs = currentRoot + "/tools/qjs";
	std::string jsArg = "quickjs:" + qjs;
	// clientMode 0: visionos (fast adaptive URLs, no JS challenge normally). clientMode 1: tv (progressive format 18
	// fallback; slower because it solves the JS challenge with QuickJS, but useful when visionos URLs are restricted).
	std::string clientArg = std::string("youtube:player_client=") + (currentClientMode == 1 ? "tv" : "visionos");
	std::vector<std::string> args = {
		"/usr/bin/python3", "-B", ytdlp,
		"--ignore-config", "--no-playlist", "--no-warnings", "--no-progress", "--no-cache-dir",
		"--socket-timeout", "15", "--retries", "2", "--extractor-retries", "1",
		"--js-runtimes", jsArg,
		"--extractor-args", clientArg,
		"-f", formatSelector(currentQuality, currentPortrait),
		// Print only the fields we use as JSON values. A full "-J" dump includes automatic_captions, which can be
		// >10 MB for some videos; this fixed 9-line output is ~5 KB and keeps the parser/memory tiny.
		"--print", "%(id)j",
		"--print", "%(title)j",
		"--print", "%(uploader)j",
		"--print", "%(channel)j",
		"--print", "%(duration)j",
		"--print", "%(is_live)j",
		"--print", "%(live_status)j",
		"--print", "%(requested_formats)j",
		"--print", "%(url)j",
		currentUrl
	};
	Spawned sp;
	if (!spawnProcess(args, sp, err)) return false;
	pid = sp.pid;
	outFd = sp.outFd;
	errFd = sp.errFd;
	if (getenv("BT_DEBUG")) btLog("extractor: spawned pid=%d quality=%d url=%s", (int)pid, currentQuality, currentUrl.c_str());
	return true;
}

bool Extractor::start(const std::string& canonicalUrl, const std::string& appRoot, int quality, std::string& err, int clientMode,
                      const std::string& stateDir, bool portrait, bool skipProbe, bool allowNative)
{
	if (nativeJob)
	{
		fastResolverCancel(nativeJob);
		nativeJob = 0;
	}
	if (st == Status::Running && pid > 0)
	{
		kill(pid, SIGKILL);
		int wst = 0;
		while (waitpid(pid, &wst, 0) < 0 && errno == EINTR) {}
	}
	closeFds();
	pid = -1;
	outBuf.clear();
	errBuf.clear();
	errMsg.clear();
	result = ResolvedMedia{};
	currentUrl = canonicalUrl;
	currentRoot = appRoot;
	currentStateDir = stateDir;
	currentQuality = quality;
	currentClientMode = clientMode;
	currentPortrait = portrait;
	currentSkipProbe = skipProbe;
	usingFast = false;
	urlsOk_ = false;
	cancelled = false;
	killSent = false;
	cancelAt = 0;
	startedAt = btNowMs();
	lastElapsed = 0;

	std::string ytdlp = appRoot + "/tools/yt-dlp";
	std::string qjs = appRoot + "/tools/qjs";
	if (access(ytdlp.c_str(), R_OK) != 0)
	{
		err = "Missing extractor: " + ytdlp;
		st = Status::Failed;
		errMsg = err;
		return false;
	}
	if (access(qjs.c_str(), X_OK) != 0 && access(qjs.c_str(), R_OK) != 0)
	{
		err = "Missing JS runtime: " + qjs;
		st = Status::Failed;
		errMsg = err;
		return false;
	}
	if (clientMode == 0)
	{
		std::string vid = allowNative ? videoIdFromCanonical(canonicalUrl) : std::string();
		if (!vid.empty())
		{
			uint64_t job = fastResolverSubmit(vid, quality, stateDir, portrait, skipProbe);
			if (job)
			{
				nativeJob = job;
				usingFast = true;
				st = Status::Running;
				if (getenv("BT_DEBUG"))
					btLog("extractor: spawned native fast resolver quality=%d portrait=%d skip_probe=%d", quality,
					      portrait ? 1 : 0, skipProbe ? 1 : 0);
				return true;
			}
		}
		std::string ferr;
		if (spawnFast(ferr))
		{
			st = Status::Running;
			return true;
		}
	}
	if (!spawnYtDlp(err))
	{
		pid = -1;
		markFailed(err);
		return false;
	}
	st = Status::Running;
	return true;
}

void Extractor::cancel()
{
	if (st != Status::Running) return;
	if (!cancelled)
	{
		cancelled = true;
		cancelAt = btNowMs();
	}
	if (nativeJob)
	{
		fastResolverCancel(nativeJob);
	}
	if (pid > 0 && !killSent)
	{
		kill(pid, SIGTERM);
		killSent = true;
	}
}

void Extractor::readPipes()
{
	char buf[65536];
	for (;;)
	{
		if (outFd < 0) break;
		ssize_t n = read(outFd, buf, sizeof buf);
		if (n > 0)
		{
			if (outBuf.size() + (size_t)n > MAX_OUT)
			{
				if (pid > 0) kill(pid, SIGKILL);
				markFailed("Extractor response too large");
				return;
			}
			outBuf.append(buf, (size_t)n);
			continue;
		}
		if (n == 0) { close(outFd); outFd = -1; }
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { close(outFd); outFd = -1; }
		break;
	}
	for (;;)
	{
		if (errFd < 0) break;
		ssize_t n = read(errFd, buf, sizeof buf);
		if (n > 0)
		{
			errBuf.append(buf, (size_t)n);
			if (errBuf.size() > MAX_ERR) errBuf.erase(0, errBuf.size() - MAX_ERR);
			continue;
		}
		if (n == 0) { close(errFd); errFd = -1; }
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { close(errFd); errFd = -1; }
		break;
	}
}

void Extractor::parseOutput()
{
	// Split the fixed 9-line --print output (values are JSON, "NA" for missing).
	std::vector<std::string> lines;
	{
		size_t p = 0;
		while (p <= outBuf.size())
		{
			size_t e = outBuf.find('\n', p);
			if (e == std::string::npos) e = outBuf.size();
			std::string ln = outBuf.substr(p, e - p);
			if (!ln.empty() && ln.back() == '\r') ln.pop_back();
			lines.push_back(ln);
			if (e == outBuf.size()) break;
			p = e + 1;
		}
		while (lines.size() > 9 && lines.back().empty()) lines.pop_back();
	}
	if (lines.size() < 9)
	{
		markFailed("Extractor returned incomplete data (" + std::to_string(lines.size()) + " lines)");
		return;
	}
	JsonValue f[9];
	for (int i = 0; i < 9; i++)
	{
		if (lines[i] == "NA" || lines[i].empty()) { f[i].type = JsonValue::Null; continue; }
		std::string perr;
		if (!btParseJson(lines[i], f[i], perr))
		{
			markFailed("Extractor returned invalid field " + std::to_string(i) + " (" + perr + ")");
			return;
		}
	}
	ResolvedMedia m;
	m.canonicalUrl = currentUrl;
	if (f[0].type == JsonValue::String) m.videoId = f[0].str;
	if (!btValidVideoId(m.videoId))
	{
		markFailed("Extractor returned an invalid video ID");
		return;
	}
	if (f[1].type == JsonValue::String) m.title = f[1].str;
	if (f[2].type == JsonValue::String && !f[2].str.empty()) m.uploader = f[2].str;
	else if (f[3].type == JsonValue::String) m.uploader = f[3].str;
	if (f[4].type == JsonValue::Number) m.duration = f[4].num;
	if (f[5].type == JsonValue::Bool) m.live = f[5].b;
	if (f[6].type == JsonValue::String && (f[6].str == "is_live" || f[6].str == "is_upcoming")) m.live = true;

	std::string single = (f[8].type == JsonValue::String) ? f[8].str : std::string();
	if (f[7].type == JsonValue::Array && !f[7].arr.empty())
	{
		for (const auto& fm : f[7].arr)
		{
			const std::string* u = fm.getStr("url");
			if (!u || u->empty()) continue;
			const std::string* vc = fm.getStr("vcodec");
			const std::string* ac = fm.getStr("acodec");
			bool hasV = vc && *vc != "none";
			bool hasA = ac && *ac != "none";
			if (hasV && m.videoUrl.empty()) m.videoUrl = *u;
			else if (hasA && m.audioUrl.empty()) m.audioUrl = *u;
			else if (single.empty()) single = *u;
		}
	}
	if (m.videoUrl.empty() && !single.empty()) m.videoUrl = single;
	if (m.videoUrl.empty())
	{
		markFailed("Extractor found no playable stream URL");
		return;
	}
	auto httpsUrl = [](const std::string& u) { return u.compare(0, 8, "https://") == 0; };
	if (!httpsUrl(m.videoUrl) || (!m.audioUrl.empty() && !httpsUrl(m.audioUrl)))
	{
		markFailed("Extractor returned a non-HTTPS stream URL");
		return;
	}
	if (m.live)
	{
		markFailed("Live streams are not supported in this PoC");
		return;
	}
	result = std::move(m);
	urlsOk_ = usingFast && !currentSkipProbe;
	lastElapsed = btNowMs() - startedAt;
	st = Status::Done;
	closeFds();
	pid = -1;
	btLog("extractor: done in %lld ms: id=%s title_len=%zu dur=%.1f audio=%d",
	      lastElapsed, result.videoId.c_str(), result.title.size(), result.duration, result.audioUrl.empty() ? 0 : 1);
}

void Extractor::reap()
{
	if (pid <= 0) return;
	int wst = 0;
	pid_t r = waitpid(pid, &wst, WNOHANG);
	if (r != pid) return;
	pid = -1;
	// drain remaining output
	readPipes();
	closeFds();
	if (cancelled)
	{
		errMsg = "Cancelled";
		st = Status::Failed;
		lastElapsed = btNowMs() - startedAt;
		return;
	}
	if (usingFast)
	{
		if (WIFEXITED(wst) && WEXITSTATUS(wst) == 0)
		{
			parseOutput();
			return;
		}
		int code = WIFEXITED(wst) ? WEXITSTATUS(wst) : -1;
		btLog("extractor: fast resolver failed (code %d); falling back to yt-dlp", code);
		usingFast = false;
		outBuf.clear();
		errBuf.clear();
		std::string e;
		if (!spawnYtDlp(e)) markFailed(e);
		return;
	}
	if (WIFEXITED(wst) && WEXITSTATUS(wst) == 0)
	{
		parseOutput();
		return;
	}
	// build useful error from stderr
	std::string detail = errBuf;
	btTrim(detail);
	// keep last ~500 chars, collapse newlines
	if (detail.size() > 600) detail = "..." + detail.substr(detail.size() - 600);
	for (char& c : detail) if (c == '\n' || c == '\r') c = ' ';
	// prefer a line containing "ERROR:"
	std::string errLine;
	size_t p = 0;
	while (p < detail.size())
	{
		size_t e = detail.find("ERROR:", p);
		if (e == std::string::npos) break;
		size_t end = detail.find("ERROR:", e + 6);
		errLine = detail.substr(e, end == std::string::npos ? std::string::npos : end - e);
		btTrim(errLine);
		p = e + 6;
	}
	char head[96];
	if (WIFEXITED(wst)) snprintf(head, sizeof head, "Extractor failed (exit %d): ", WEXITSTATUS(wst));
	else snprintf(head, sizeof head, "Extractor failed (signal %d): ", WIFSIGNALED(wst) ? WTERMSIG(wst) : 0);
	std::string msg = head + (errLine.empty() ? detail : errLine);
	if (msg.size() > 500) msg = msg.substr(0, 500) + "...";
	markFailed(msg.empty() ? "Extractor failed" : msg);
}

void Extractor::poll()
{
	if (st != Status::Running) return;
	if (nativeJob)
	{
		FastResolveOutcome out;
		if (!fastResolverPoll(nativeJob, out))
		{
			if (!cancelled && btNowMs() - startedAt > TIMEOUT_MS)
			{
				fastResolverCancel(nativeJob);
				nativeJob = 0;
				markFailed("Extraction timed out (120 s)");
			}
			return;
		}
		nativeJob = 0;
		lastElapsed = out.elapsedMs;
		if (cancelled || out.cancelled)
		{
			errMsg = "Cancelled";
			st = Status::Failed;
			lastElapsed = btNowMs() - startedAt;
			pid = -1;
			closeFds();
			return;
		}
		if (out.ok)
		{
			result = out.media;
			urlsOk_ = out.probed;
			lastElapsed = out.elapsedMs;
			st = Status::Done;
			pid = -1;
			closeFds();
			btLog("extractor: done in %lld ms (native): id=%s title_len=%zu dur=%.1f audio=%d",
			      lastElapsed, result.videoId.c_str(), result.title.size(), result.duration,
			      result.audioUrl.empty() ? 0 : 1);
			return;
		}
		if (out.error.compare(0, 4, "net:") == 0)
		{
			markFailed("Could not reach YouTube while resolving video (" + out.error.substr(5) + ")");
			return;
		}
		if (out.error == "fallback: live")
		{
			markFailed("Live streams are not supported in this PoC");
			return;
		}
		btLog("extractor: native fast resolver failed (%s); trying python fast resolver", out.error.c_str());
		usingFast = false;
		outBuf.clear();
		errBuf.clear();
		urlsOk_ = false;
		std::string ferr;
		if (spawnFast(ferr))
		{
			st = Status::Running;
			return;
		}
		btLog("extractor: python fast resolver unavailable (%s); falling back to yt-dlp", ferr.c_str());
		std::string yerr;
		if (!spawnYtDlp(yerr)) markFailed(yerr);
		else st = Status::Running;
		return;
	}
	readPipes();
	long long now = btNowMs();
	if (cancelled)
	{
		if (now - cancelAt > 300 && pid > 0) kill(pid, SIGKILL);
	}
	else if (now - startedAt > TIMEOUT_MS)
	{
		btLog("extractor: timeout after %lld ms, killing pid %d", now - startedAt, (int)pid);
		if (pid > 0) kill(pid, SIGKILL);
		if (pid > 0) { int wst = 0; waitpid(pid, &wst, 0); }
		markFailed("Extraction timed out (120 s)");
		return;
	}
	reap();
}
