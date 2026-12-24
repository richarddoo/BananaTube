// BananaTube Kids feed helper process lifecycle (anonymous, local state only).
#include "kidsfeed.h"
#include "common.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {

constexpr int kSourceLimit = 40;
constexpr long long kTimeoutMs = 20000;

std::string kidJson(const std::string& s)
{
	std::string o;
	o.reserve(s.size() + 8);
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': o += "\\\""; break;
		case '\\': o += "\\\\"; break;
		case '\n': o += "\\n"; break;
		case '\r': o += "\\r"; break;
		case '\t': o += "\\t"; break;
		default:
			if (c < 0x20) continue;
			o += (char)c;
			break;
		}
	}
	return o;
}

std::vector<std::string> kidSplitTabs(const std::string& line)
{
	std::vector<std::string> out;
	size_t p = 0;
	for (;;)
	{
		size_t t = line.find('\t', p);
		if (t == std::string::npos)
		{
			out.push_back(line.substr(p));
			break;
		}
		out.push_back(line.substr(p, t - p));
		p = t + 1;
	}
	return out;
}

bool kidValidChannel(const std::string& s)
{
	if (s.size() != 24 || s.compare(0, 2, "UC") != 0) return false;
	for (size_t i = 2; i < s.size(); i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

bool kidValidCategoryId(const std::string& s)
{
	if (s.empty() || s.size() > 32) return false;
	for (unsigned char c : s)
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
	return true;
}

} // namespace

void KidsFeedService::init(const std::string& appRoot, const std::string& stateDir)
{
	appRoot_ = appRoot;
	stateDir_ = stateDir;
	reqPath_ = stateDir_ + "/kids_request.json";
	outPath_ = stateDir_ + "/kids_feed.tsv";
	logPath_ = stateDir_ + "/kids_tool.log";
	removeTempFiles(true);
}

void KidsFeedService::removeTempFiles(bool removeLog)
{
	if (!stateDir_.empty())
	{
		unlink(reqPath_.c_str());
		unlink((reqPath_ + ".tmp").c_str());
		unlink(outPath_.c_str());
		unlink((outPath_ + ".tmp").c_str());
		if (removeLog) unlink(logPath_.c_str());
	}
}

void KidsFeedService::shutdown()
{
	cancel();
	removeTempFiles(true);
}

void KidsFeedService::cancel()
{
	if (pid_ > 0)
	{
		kill(pid_, SIGTERM);
		int st = 0;
		bool reaped = false;
		for (int i = 0; i < 20; i++)
		{
			pid_t r = waitpid(pid_, &st, WNOHANG);
			if (r == pid_ || (r < 0 && errno == ECHILD))
			{
				reaped = true;
				break;
			}
			usleep(15000);
		}
		if (!reaped)
		{
			kill(pid_, SIGKILL);
			waitpid(pid_, &st, 0);
		}
		pid_ = -1;
	}
	removeTempFiles(false);
	items_.clear();
	error_.clear();
	resultId_ = 0;
}

bool KidsFeedService::writeRequest(int level, const std::string& mode, const std::string& category,
                                   const std::vector<KidsFeedCategory>& categories,
                                   const std::vector<std::string>& allowed, long long nonce)
{
	std::string s;
	s.reserve(16384);
	s += "{\"level\":" + std::to_string(level);
	s += ",\"mode\":\"" + kidJson(mode) + "\"";
	s += ",\"category\":\"" + kidJson(category) + "\"";
	s += ",\"nonce\":" + std::to_string(nonce);
	s += ",\"limit\":" + std::to_string(kSourceLimit);
	s += ",\"allowed\":[";
	for (size_t i = 0; i < allowed.size(); i++)
	{
		if (i) s += ',';
		s += "\"" + kidJson(allowed[i]) + "\"";
	}
	s += "],\"categories\":[";
	for (size_t ci = 0; ci < categories.size(); ci++)
	{
		if (ci) s += ',';
		const KidsFeedCategory& c = categories[ci];
		s += "{\"id\":\"" + kidJson(c.id) + "\",\"name\":\"" + kidJson(c.name) + "\",\"buckets\":[";
		for (size_t bi = 0; bi < c.buckets.size(); bi++)
		{
			if (bi) s += ',';
			const KidsFeedBucket& b = c.buckets[bi];
			s += "{\"label\":\"" + kidJson(b.label) + "\",\"channels\":[";
			for (size_t i = 0; i < b.channels.size(); i++)
			{
				if (i) s += ',';
				s += "\"" + kidJson(b.channels[i]) + "\"";
			}
			s += "],\"queries\":[";
			for (size_t i = 0; i < b.queries.size(); i++)
			{
				if (i) s += ',';
				s += "\"" + kidJson(b.queries[i]) + "\"";
			}
			s += "]";
			if (b.searchOnly) s += ",\"searchOnly\":true";
			s += "}";
		}
		s += "]}";
	}
	s += "]}";
	if (s.size() > 200 * 1024) return false;
	std::string tmp = reqPath_ + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return false;
	bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
	if (ok && fflush(f) != 0) ok = false;
	if (ok && fsync(fileno(f)) != 0) ok = false;
	if (fclose(f) != 0) ok = false;
	if (!ok || rename(tmp.c_str(), reqPath_.c_str()) != 0)
	{
		unlink(tmp.c_str());
		return false;
	}
	return true;
}

bool KidsFeedService::spawn()
{
	std::string script = appRoot_ + "/tools/kids_feed.py";
	std::vector<std::string> args = {"/usr/bin/python3", "-B", script, stateDir_, reqPath_, outPath_};
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(nullptr);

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
	posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, logPath_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
	posix_spawn_file_actions_adddup2(&fa, STDOUT_FILENO, STDERR_FILENO);
	pid_t pid = -1;
	int rc = posix_spawn(&pid, "/usr/bin/python3", &fa, nullptr, argv.data(), envp.data());
	posix_spawn_file_actions_destroy(&fa);
	if (rc != 0)
	{
		btLog("kids: could not start feed helper: %s", strerror(rc));
		return false;
	}
	pid_ = pid;
	startedMs_ = btNowMs();
	return true;
}

uint64_t KidsFeedService::request(int level, const std::string& mode, const std::string& category,
                                  const std::vector<KidsFeedCategory>& categories,
                                  const std::vector<std::string>& allowed, long long nonce)
{
	cancel();
	reqId_ = ++nextReq_;
	startedMs_ = 0;
	if (!writeRequest(level, mode, category, categories, allowed, nonce))
	{
		fail("Could not prepare Kids feed request");
		return reqId_;
	}
	unlink(outPath_.c_str());
	if (!spawn())
	{
		fail("Could not start Kids feed helper");
		return reqId_;
	}
	return reqId_;
}

void KidsFeedService::fail(const std::string& msg)
{
	pid_ = -1;
	items_.clear();
	error_ = msg;
	resultId_ = reqId_;
	version_++;
	removeTempFiles(false);
	btLog("kids: %s", msg.c_str());
}

void KidsFeedService::finish(int status)
{
	pid_ = -1;
	long long elapsedMs = startedMs_ > 0 ? btNowMs() - startedMs_ : 0;
	startedMs_ = 0;
	if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0))
	{
		btLog("kids: feed helper failed (code=%d)", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		fail("Could not load Kids feed");
		return;
	}
	std::vector<YtItem> loaded;
	std::ifstream f(outPath_);
	std::string line;
	size_t lines = 0;
	while (std::getline(f, line))
	{
		if (++lines > 400) break;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		auto p = kidSplitTabs(line);
		if (p.size() < 8 || !btValidVideoId(p[0])) continue;
		YtItem it;
		it.videoId = p[0];
		it.title = p[1].empty() ? p[0] : p[1].substr(0, 300);
		it.channel = p[2].substr(0, 200);
		it.channelId = kidValidChannel(p[3]) ? p[3] : "";
		it.duration = p[4].substr(0, 20);
		it.views = p[5].substr(0, 60);
		it.published = p[6].substr(0, 80);
		it.kidsCategory = kidValidCategoryId(p[7]) ? p[7] : "";
		loaded.push_back(std::move(it));
		if (loaded.size() >= 60) break;
	}
	items_ = std::move(loaded);
	error_.clear();
	resultId_ = reqId_;
	version_++;
	removeTempFiles(false);
	btLog("kids: feed ready (%zu items in %lld ms)", items_.size(), elapsedMs);
}

void KidsFeedService::poll()
{
	if (pid_ <= 0) return;
	int st = 0;
	pid_t r = waitpid(pid_, &st, WNOHANG);
	if (r == pid_)
	{
		finish(st);
		return;
	}
	if (r < 0 && errno == ECHILD)
	{
		finish(1);
		return;
	}
	if (startedMs_ > 0 && btNowMs() - startedMs_ > kTimeoutMs)
	{
		kill(pid_, SIGTERM);
		usleep(100000);
		kill(pid_, SIGKILL);
		waitpid(pid_, &st, 0);
		btLog("kids: feed helper timed out");
		fail("Kids feed timed out");
	}
}
