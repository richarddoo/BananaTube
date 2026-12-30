// BananaTube local profile: imported/signed-in subscriptions & history + anonymous For You recommendations.
#include "localprofile.h"
#include "auth.h"
#include "blocked_topics.h"
#include "common.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

extern char** environ;

namespace {

constexpr size_t MAX_SUBS = 5000;
constexpr size_t MAX_HIST = 5000;
constexpr long long REC_STALE_SEC = 6 * 3600;
constexpr long long SUB_FEED_STALE_SEC = 30 * 60;

std::string profSanitize(const std::string& s)
{
	std::string o;
	o.reserve(s.size());
	for (char c : s)
		if (c != '\t' && c != '\n' && c != '\r') o += c;
	return o;
}

std::string profSanitizeText(const std::string& s, size_t limit)
{
	std::string o;
	o.reserve(s.size());
	for (unsigned char c : s)
	{
		if (c < 32 || c == 127) o += ' ';
		else o += (char)c;
	}
	while (!o.empty() && (o.back() == ' ' || o.back() == '\t')) o.pop_back();
	if (o.size() > limit) o.resize(limit);
	return o;
}

std::string profLower(const std::string& s)
{
	std::string o;
	o.reserve(s.size());
	for (unsigned char c : s) o += (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
	return o;
}

bool subAlphabetical(const LocalSubInfo& a, const LocalSubInfo& b)
{
	std::string at = profLower(a.title.empty() ? a.channelId : a.title);
	std::string bt = profLower(b.title.empty() ? b.channelId : b.title);
	if (at != bt) return at < bt;
	return a.channelId < b.channelId;
}

void sortSubsAlphabetical(std::vector<LocalSubInfo>& subs)
{
	std::stable_sort(subs.begin(), subs.end(), subAlphabetical);
}

bool validPreviewName(const std::string& n, const char* prefix)
{
	size_t plen = strlen(prefix);
	if (n.size() <= plen + 4 || n.compare(0, plen, prefix) != 0) return false;
	if (n.compare(n.size() - 4, 4, ".tsv") != 0) return false;
	for (size_t i = plen; i + 4 < n.size(); i++)
		if (n[i] < '0' || n[i] > '9') return false;
	return true;
}

bool validChannelId(const std::string& s)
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

bool writeFileAtomic(const std::string& path, const std::string& data)
{
	std::string tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f) return false;
	bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
	if (ok && fflush(f) != 0) ok = false;
	if (ok && fsync(fileno(f)) != 0) ok = false;
	if (fclose(f) != 0) ok = false;
	if (!ok)
	{
		unlink(tmp.c_str());
		return false;
	}
	if (rename(tmp.c_str(), path.c_str()) != 0)
	{
		unlink(tmp.c_str());
		return false;
	}
	return true;
}

std::vector<std::string> splitTabs(const std::string& line)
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

bool parseFeedItem(const std::vector<std::string>& p, YtItem& it)
{
	if (p.size() < 7 || !btValidVideoId(p[0])) return false;
	it.videoId = p[0];
	it.title = p[1].empty() ? p[0] : p[1];
	it.channel = p[2];
	it.channelId = validChannelId(p[3]) ? p[3] : "";
	it.duration = p[4];
	it.views = p[5];
	it.published = p[6];
	return true;
}

bool loadFeedFile(const std::string& path, std::vector<YtItem>& out, long long& built, bool* durationsTag = nullptr)
{
	out.clear();
	built = 0;
	if (durationsTag) *durationsTag = false;
	std::ifstream f(path);
	if (!f) return false;
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		if (line[0] == '#')
		{
			size_t p = line.find("built=");
			if (p != std::string::npos) built = atoll(line.c_str() + p + 6);
			if (durationsTag && line.find("durations=1") != std::string::npos) *durationsTag = true;
			continue;
		}
		auto p = splitTabs(line);
		YtItem it;
		if (parseFeedItem(p, it)) out.push_back(std::move(it));
	}
	return true;
}

bool loadHomeTopicsFile(const std::string& path, std::vector<LocalHomeTopic>& out, long long& built)
{
	out.clear();
	built = 0;
	std::ifstream f(path);
	if (!f) return false;
	constexpr size_t MAX_TOPICS = 12;
	constexpr size_t MAX_TOPIC_ITEMS = 120;
	std::string line;
	std::vector<YtItem>* cur = nullptr;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		if (line[0] == '#')
		{
			if (line.compare(0, 7, "#topic\t") == 0)
			{
				cur = nullptr;
				auto p = splitTabs(line);
				if (p.size() < 3 || out.size() >= MAX_TOPICS) continue;
				std::string id = profSanitizeText(p[1], 32);
				std::string name = profSanitizeText(p[2], 60);
				if (id.empty() || name.empty()) continue;
				LocalHomeTopic t;
				t.id = std::move(id);
				t.name = std::move(name);
				out.push_back(std::move(t));
				cur = &out.back().items;
			}
			else
			{
				size_t pos = line.find("built=");
				if (pos != std::string::npos) built = atoll(line.c_str() + pos + 6);
			}
			continue;
		}
		if (!cur || cur->size() >= MAX_TOPIC_ITEMS) continue;
		auto p = splitTabs(line);
		YtItem it;
		if (parseFeedItem(p, it)) cur->push_back(std::move(it));
	}
	if (built <= 0) built = (long long)time(nullptr);
	return true;
}

bool spawnTool(const std::string& appRoot, const std::string& stateDir, const std::vector<std::string>& extraArgs,
               const std::string& logPath, pid_t& pidOut)
{
	std::string script = appRoot + "/tools/import_tool.py";
	std::vector<std::string> args = {"/usr/bin/python3", "-B", script};
	for (const auto& a : extraArgs) args.push_back(a);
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
	std::string log = logPath.empty() ? "/dev/null" : logPath;
	posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
	posix_spawn_file_actions_adddup2(&fa, STDOUT_FILENO, STDERR_FILENO);
	pid_t pid = -1;
	int rc = posix_spawn(&pid, "/usr/bin/python3", &fa, nullptr, argv.data(), envp.data());
	posix_spawn_file_actions_destroy(&fa);
	(void)stateDir;
	if (rc != 0)
	{
		btLog("profile: could not start import helper: %s", strerror(rc));
		return false;
	}
	pidOut = pid;
	return true;
}

void killAndReap(pid_t& pid, int graceMs = 400)
{
	if (pid <= 0) return;
	kill(pid, SIGTERM);
	int st = 0;
	for (int i = 0; i < graceMs / 20; i++)
	{
		pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD))
		{
			pid = -1;
			return;
		}
		usleep(20000);
	}
	kill(pid, SIGKILL);
	waitpid(pid, &st, 0);
	pid = -1;
}

bool readKvFile(const std::string& path, std::vector<std::pair<std::string, std::string>>& out)
{
	std::ifstream f(path);
	if (!f) return false;
	std::string line;
	int lines = 0;
	while (std::getline(f, line))
	{
		if (++lines > 100) break;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		size_t eq = line.find('=');
		if (eq == std::string::npos || eq > 40) continue;
		std::string key = line.substr(0, eq), val = line.substr(eq + 1);
		if (val.size() > 2000) continue;
		out.push_back({std::move(key), std::move(val)});
	}
	return true;
}

std::string kvGet(const std::vector<std::pair<std::string, std::string>>& kv, const char* key)
{
	for (const auto& p : kv)
		if (p.first == key) return p.second;
	return "";
}

bool readWholeFile(const std::string& path, std::string& out)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	return true;
}

bool fileExists(const std::string& path)
{
	struct stat st{};
	return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string accountSubsContent(std::vector<LocalSubInfo> subs)
{
	sortSubsAlphabetical(subs);
	std::string data = "# BananaTube signed-in account subscriptions\n";
	for (const auto& s : subs)
		data += profSanitize(s.channelId) + "\t" + profSanitize(s.title) + "\t" + profSanitize(s.url) + "\n";
	return data;
}

std::string accountHistoryContent(const std::vector<LocalHistoryInfo>& rows)
{
	std::string data = "# BananaTube signed-in account watch history (newest first)\n";
	for (const auto& h : rows)
		data += profSanitize(h.videoId) + "\t" + std::to_string(h.watchedAt) + "\t" + profSanitize(h.title) + "\t" +
		        profSanitize(h.channel) + "\t" + profSanitize(h.channelId) + "\n";
	return data;
}

void loadAccountHistoryRows(const std::string& path, std::vector<LocalHistoryInfo>& rows)
{
	rows.clear();
	std::ifstream f(path);
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		auto p = splitTabs(line);
		if (p.size() < 5 || !btValidVideoId(p[0])) continue;
		bool dup = false;
		for (const auto& ex : rows)
			if (ex.videoId == p[0]) { dup = true; break; }
		if (dup) continue;
		LocalHistoryInfo h;
		h.videoId = p[0];
		h.watchedAt = atoll(p[1].c_str());
		h.title = p[2].substr(0, 300);
		h.channel = p[3].substr(0, 200);
		h.channelId = p[4].substr(0, 40);
		rows.push_back(std::move(h));
		if (rows.size() >= MAX_HIST) break;
	}
}

} // namespace

LocalProfileService::LocalProfileService() = default;

LocalProfileService::~LocalProfileService()
{
	shutdown();
}

void LocalProfileService::init(const std::string& appRoot, const std::string& stateDir)
{
	appRoot_ = appRoot;
	stateDir_ = stateDir;
	statusPath_ = stateDir_ + "/import_server_status.txt";
	stop_ = false;
	accountYt_.setHideShorts(false);
	accountYt_.setAuth(auth_);
	{
		std::lock_guard<std::mutex> g(m_);
		loadSubsLocked();
		loadHistoryLocked();
		loadBlockedLocked();
		loadBlockedTopicsLocked();
		signedIn_ = auth_ && auth_->signedIn();
		loadAccountDataLocked();
		bool purged = false;
		if (!signedIn_ && (accountSubsCount_ > 0 || accountHistCount_ > 0 ||
		                   fileExists(stateDir_ + "/account_subs.tsv") ||
		                   fileExists(stateDir_ + "/account_history.tsv")))
		{
			clearAccountFilesLocked();
			clearRecsLocked();
			purged = true;
		}
		loadRecsLocked();
		loadHomeTopicsLocked();
		loadSubFeedLocked();
		version_.fetch_add(1);
		recVersion_.fetch_add(1);
		uiVersion_.fetch_add(1);
		if (hasProfileInputsLocked())
		{
			long long now = (long long)time(nullptr);
			bool recStale = purged || recBuiltAt_ <= 0 || homeTopicsBuiltAt_ <= 0 || now - recBuiltAt_ > REC_STALE_SEC ||
			                accountFilesNewerThanRecLocked();
			bool feedStale = !subs_.empty() &&
			                 (subFeedBuiltAt_ <= 0 || now - subFeedBuiltAt_ > SUB_FEED_STALE_SEC || !subFeedDurations_);
			if (recStale || feedStale)
			{
				recWant_ = true;
				recWantForce_ = false;
				recWantFresh_ = false;
			}
		}
		if (signedIn_ && !syncPaused_)
		{
			syncWant_ = true;
			syncWantForce_ = false;
			syncWantFresh_ = false;
		}
	}
	btLog("profile: loaded subs=%zu history=%zu recs=%zu topics=%zu feed=%zu account_subs=%zu account_history=%zu signed_in=%d",
	      subsCount(), historyCount(), recCount(), topicsCount(), subFeed_.size(), accountSubsCount_, accountHistCount_,
	      signedIn_ ? 1 : 0);
}

void LocalProfileService::setAuth(GoogleAuthService* auth)
{
	auth_ = auth;
	accountYt_.setAuth(auth);
}

void LocalProfileService::shutdown()
{
	stop_ = true;
	stopImportSession();
	{
		std::lock_guard<std::mutex> g(m_);
		cancelAccountSyncLocked();
	}
	accountYt_.cancel();
	accountYt_.shutdown();
	pid_t c = recChild_.load();
	if (c > 0) kill(c, SIGTERM);
	if (recThread_.joinable()) recThread_.join();
	recChild_.store(0);
	{
		std::lock_guard<std::mutex> g(m_);
		recWant_ = false;
		recWantFresh_ = false;
		recBuilding_ = false;
	}
}

void LocalProfileService::setSignedIn(bool signedIn)
{
	bool cancelSync = false;
	{
		std::lock_guard<std::mutex> g(m_);
		bool wasSignedIn = signedIn_;
		if (signedIn)
		{
			signedIn_ = true;
			loadAccountDataLocked();
			if (!wasSignedIn)
			{
				syncWant_ = true;
				syncWantForce_ = false;
				syncWantFresh_ = false;
				version_.fetch_add(1);
				if (hasProfileInputsLocked() && accountFilesNewerThanRecLocked())
				{
					recWant_ = true;
					recWantForce_ = true;
					recWantFresh_ = false;
				}
				btLog("profile: signed in; account profile sync queued");
			}
		}
		else
		{
			signedIn_ = false;
			bool hadAccount = accountSubsCount_ > 0 || accountHistCount_ > 0 ||
			                  fileExists(stateDir_ + "/account_subs.tsv") ||
			                  fileExists(stateDir_ + "/account_history.tsv");
			bool hadActiveSync = syncActive_ || syncWant_;
			cancelAccountSyncLocked();
			clearAccountFilesLocked();
			if (wasSignedIn || hadAccount || hadActiveSync)
			{
				if (hadAccount || hadActiveSync)
				{
					recGen_.fetch_add(1);
					pid_t rp = recChild_.load();
					if (rp > 0) kill(rp, SIGTERM);
					clearRecsLocked();
					if (hasProfileInputsLocked())
					{
						recWant_ = true;
						recWantForce_ = true;
						recWantFresh_ = false;
					}
				}
				version_.fetch_add(1);
				uiVersion_.fetch_add(1);
				btLog("profile: signed out; account profile cleared%s",
				      (hadAccount || hadActiveSync) ? " and recommendations reset" : "");
			}
			cancelSync = hadAccount || hadActiveSync;
		}
	}
	if (cancelSync) accountYt_.cancel();
}

bool LocalProfileService::signedIn() const
{
	std::lock_guard<std::mutex> g(m_);
	return signedIn_;
}

void LocalProfileService::requestAccountSync(bool force)
{
	std::lock_guard<std::mutex> g(m_);
	if (!signedIn_ || syncPaused_) return;
	if (syncActive_)
	{
		// The active sync already fetches fresh account data; keep a manual refresh's request
		// for a fresh profile rebuild if that sync changes the account files.
		if (force) syncFresh_ = true;
		return;
	}
	syncWant_ = true;
	if (force)
	{
		syncWantForce_ = true;
		syncWantFresh_ = true;
	}
}

void LocalProfileService::setAccountSyncPaused(bool paused)
{
	bool cancel = false;
	{
		std::lock_guard<std::mutex> g(m_);
		if (syncPaused_ == paused) return;
		syncPaused_ = paused;
		if (paused)
		{
			cancel = syncActive_ || syncWant_;
			cancelAccountSyncLocked();
		}
		else if (signedIn_)
		{
			syncWant_ = true;
			syncWantForce_ = false;
			syncWantFresh_ = false;
		}
	}
	if (cancel) accountYt_.cancel();
}

bool LocalProfileService::hasProfileInputsLocked() const
{
	return !subs_.empty() || !hist_.empty() ||
	       (signedIn_ && (accountSubsCount_ > 0 || accountHistCount_ > 0));
}

bool LocalProfileService::accountFilesNewerThanRecLocked() const
{
	long long newest = 0;
	for (const char* name : {"/account_subs.tsv", "/account_history.tsv"})
	{
		struct stat st{};
		if (stat((stateDir_ + name).c_str(), &st) == 0 && S_ISREG(st.st_mode) && (long long)st.st_mtime > newest)
			newest = (long long)st.st_mtime;
	}
	return newest > 0 && newest > recBuiltAt_;
}

void LocalProfileService::loadAccountDataLocked()
{
	accountSubs_.clear();
	accountSubsCount_ = 0;
	accountHistCount_ = 0;
	{
		std::ifstream f(stateDir_ + "/account_subs.tsv");
		std::string line;
		while (std::getline(f, line))
		{
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty() || line[0] == '#') continue;
			auto p = splitTabs(line);
			if (p.size() < 3 || !validChannelId(p[0])) continue;
			bool dup = false;
			for (const auto& s : accountSubs_) if (s.channelId == p[0]) { dup = true; break; }
			if (dup) continue;
			LocalSubInfo s;
			s.channelId = p[0];
			s.title = p[1].empty() ? p[0] : p[1].substr(0, 200);
			s.url = p[2].substr(0, 300);
			accountSubs_.push_back(std::move(s));
			if (accountSubs_.size() >= MAX_SUBS) break;
		}
		sortSubsAlphabetical(accountSubs_);
		accountSubsCount_ = accountSubs_.size();
	}
	{
		std::ifstream f(stateDir_ + "/account_history.tsv");
		std::string line;
		while (std::getline(f, line))
		{
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty() || line[0] == '#') continue;
			auto p = splitTabs(line);
			if (p.size() >= 5 && btValidVideoId(p[0])) accountHistCount_++;
			if (accountHistCount_ >= MAX_HIST) break;
		}
	}
}

void LocalProfileService::clearAccountFilesLocked()
{
	unlink((stateDir_ + "/account_subs.tsv").c_str());
	unlink((stateDir_ + "/account_subs.tsv.tmp").c_str());
	unlink((stateDir_ + "/account_history.tsv").c_str());
	unlink((stateDir_ + "/account_history.tsv.tmp").c_str());
	accountSubs_.clear();
	accountSubsCount_ = 0;
	accountHistCount_ = 0;
	accountSubBusy_ = false;
	accountSubNotice_.clear();
	accountSubNoticeOk_ = false;
}

void LocalProfileService::cancelAccountSyncLocked()
{
	syncActive_ = false;
	syncWant_ = false;
	syncWantForce_ = false;
	syncWantFresh_ = false;
	syncFresh_ = false;
	syncPhase_ = ACCT_IDLE;
	syncReqId_ = 0;
	syncPages_ = 0;
	syncStartMs_ = 0;
	syncChannelsOk_ = false;
	syncHistoryOk_ = false;
	syncSubs_.clear();
	syncHist_.clear();
}

bool LocalProfileService::hasData() const
{
	std::lock_guard<std::mutex> g(m_);
	return hasProfileInputsLocked();
}

size_t LocalProfileService::topicsCount() const
{
	std::lock_guard<std::mutex> g(m_);
	return homeTopics_.size();
}

size_t LocalProfileService::subsCount() const
{
	std::lock_guard<std::mutex> g(m_);
	return subs_.size();
}

size_t LocalProfileService::historyCount() const
{
	std::lock_guard<std::mutex> g(m_);
	return hist_.size();
}

size_t LocalProfileService::recCount() const
{
	std::lock_guard<std::mutex> g(m_);
	return recs_.size();
}

bool LocalProfileService::recBuilding() const
{
	std::lock_guard<std::mutex> g(m_);
	return recBuilding_;
}

std::string LocalProfileService::recError() const
{
	std::lock_guard<std::mutex> g(m_);
	return recError_;
}

long long LocalProfileService::recBuiltAt() const
{
	std::lock_guard<std::mutex> g(m_);
	return recBuiltAt_;
}

bool LocalProfileService::recStale() const
{
	std::lock_guard<std::mutex> g(m_);
	if (recBuiltAt_ <= 0 || homeTopicsBuiltAt_ <= 0) return true;
	if (accountFilesNewerThanRecLocked()) return true;
	return (long long)time(nullptr) - recBuiltAt_ > REC_STALE_SEC;
}

std::vector<LocalSubInfo> LocalProfileService::subscriptions() const
{
	std::lock_guard<std::mutex> g(m_);
	return subs_;
}

bool LocalProfileService::isSubscribed(const std::string& channelId) const
{
	if (!validChannelId(channelId)) return false;
	std::lock_guard<std::mutex> g(m_);
	for (const auto& s : subs_)
		if (s.channelId == channelId) return true;
	return false;
}

bool LocalProfileService::isAccountSubscribedLocked(const std::string& channelId) const
{
	if (!validChannelId(channelId)) return false;
	for (const auto& s : accountSubs_)
		if (s.channelId == channelId) return true;
	return false;
}

bool LocalProfileService::isAccountSubscribed(const std::string& channelId) const
{
	std::lock_guard<std::mutex> g(m_);
	return isAccountSubscribedLocked(channelId);
}

bool LocalProfileService::accountSubscriptionBusy() const
{
	std::lock_guard<std::mutex> g(m_);
	return accountSubBusy_;
}

std::string LocalProfileService::accountSubscriptionNotice() const
{
	std::lock_guard<std::mutex> g(m_);
	return accountSubNotice_;
}

bool LocalProfileService::accountSubscriptionNoticeOk() const
{
	std::lock_guard<std::mutex> g(m_);
	return accountSubNoticeOk_;
}

void LocalProfileService::setAccountSubscription(const std::string& channelId, const std::string& title, bool subscribe)
{
	if (!validChannelId(channelId)) return;
	std::lock_guard<std::mutex> g(m_);
	if (!signedIn_ || accountSubBusy_) return;
	if (isAccountSubscribedLocked(channelId) == subscribe)
	{
		accountSubNotice_ = subscribe ? "Already subscribed" : "Not subscribed";
		accountSubNoticeOk_ = true;
		subVersion_.fetch_add(1);
		uiVersion_.fetch_add(1);
		return;
	}
	accountSubBusy_ = true;
	accountSubChannelId_ = channelId;
	accountSubTitle_ = profSanitizeText(title.empty() ? channelId : title, 200);
	accountSubWanted_ = subscribe;
	accountSubNotice_.clear();
	accountSubReqId_ = accountYt_.setSubscription(channelId, subscribe);
	uiVersion_.fetch_add(1);
	btLog("profile: account subscription %s requested %s", subscribe ? "subscribe" : "unsubscribe", channelId.c_str());
}

void LocalProfileService::pollAccountSubscription()
{
	std::vector<YtSubscriptionResult> results = accountYt_.takeSubscriptionResults();
	if (results.empty()) return;
	std::lock_guard<std::mutex> g(m_);
	for (const auto& r : results)
	{
		if (!accountSubBusy_ || r.id != accountSubReqId_) continue;
		accountSubBusy_ = false;
		if (r.ok)
		{
			if (syncActive_ || syncReqId_ != 0)
			{
				cancelAccountSyncLocked();
				accountYt_.cancel();
			}
			if (accountSubWanted_)
			{
				if (!isAccountSubscribedLocked(accountSubChannelId_))
				{
					LocalSubInfo s;
					s.channelId = accountSubChannelId_;
					s.title = accountSubTitle_.empty() ? accountSubChannelId_ : accountSubTitle_;
					s.url = "https://www.youtube.com/channel/" + accountSubChannelId_;
					accountSubs_.push_back(std::move(s));
					sortSubsAlphabetical(accountSubs_);
				}
			}
			else
			{
				for (auto it = accountSubs_.begin(); it != accountSubs_.end();)
				{
					if (it->channelId == accountSubChannelId_) it = accountSubs_.erase(it);
					else ++it;
				}
				bool localRemoved = false;
				for (auto it = subs_.begin(); it != subs_.end();)
				{
					if (it->channelId == accountSubChannelId_)
					{
						it = subs_.erase(it);
						localRemoved = true;
					}
					else ++it;
				}
				if (localRemoved) saveSubsLocked();
			}
			accountSubsCount_ = accountSubs_.size();
			if (!writeFileAtomic(stateDir_ + "/account_subs.tsv", accountSubsContent(accountSubs_)))
				btLog("profile: could not write account_subs.tsv");
			accountSubNotice_ = accountSubWanted_
			                        ? ("Subscribed to " + (accountSubTitle_.empty() ? accountSubChannelId_ : accountSubTitle_))
			                        : ("Unsubscribed from " + (accountSubTitle_.empty() ? accountSubChannelId_ : accountSubTitle_));
			accountSubNoticeOk_ = true;
			version_.fetch_add(1);
			recGen_.fetch_add(1);
			pid_t rp = recChild_.load();
			if (rp > 0) kill(rp, SIGTERM);
			if (hasProfileInputsLocked())
			{
				recWant_ = true;
				recWantForce_ = true;
				recWantFresh_ = false;
			}
			btLog("profile: account subscription %s %s", accountSubWanted_ ? "added" : "removed",
			      accountSubChannelId_.c_str());
		}
		else
		{
			accountSubNotice_ = accountSubWanted_ ? "Couldn't subscribe. Try again." : "Couldn't unsubscribe. Try again.";
			accountSubNoticeOk_ = false;
			btLog("profile: account subscription %s failed: %s", accountSubWanted_ ? "subscribe" : "unsubscribe",
			      r.error.c_str());
		}
		subVersion_.fetch_add(1);
		uiVersion_.fetch_add(1);
	}
}

std::vector<LocalBlockedChannel> LocalProfileService::blockedChannels() const
{
	std::lock_guard<std::mutex> g(m_);
	return blocked_;
}

bool LocalProfileService::isChannelBlocked(const std::string& channelId) const
{
	if (!validChannelId(channelId)) return false;
	std::lock_guard<std::mutex> g(m_);
	for (const auto& b : blocked_)
		if (b.channelId == channelId) return true;
	return false;
}

void LocalProfileService::setChannelBlocked(const std::string& channelId, const std::string& title, bool blocked)
{
	if (!validChannelId(channelId)) return;
	bool changed = false;
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = blocked_.begin();
		for (; it != blocked_.end(); ++it)
			if (it->channelId == channelId) break;
		if (blocked)
		{
			if (it == blocked_.end())
			{
				if (blocked_.size() >= 2000) blocked_.erase(blocked_.begin());
				LocalBlockedChannel b;
				b.channelId = channelId;
				b.title = profSanitizeText(title.empty() ? channelId : title, 200);
				blocked_.push_back(std::move(b));
				changed = true;
			}
		}
		else if (it != blocked_.end())
		{
			blocked_.erase(it);
			changed = true;
		}
		if (!changed) return;
		saveBlockedLocked();
		version_.fetch_add(1);
		uiVersion_.fetch_add(1);
		if (hasProfileInputsLocked())
		{
			recGen_.fetch_add(1);
			pid_t rp = recChild_.load();
			if (rp > 0) kill(rp, SIGTERM);
			recWant_ = true;
			recWantForce_ = true;
			recWantFresh_ = false;
		}
	}
	if (changed) btLog("profile: channel %s %s", blocked ? "blocked" : "unblocked", channelId.c_str());
}

std::vector<LocalBlockedTopic> LocalProfileService::blockedTopics() const
{
	std::lock_guard<std::mutex> g(m_);
	return blockedTopics_;
}

bool LocalProfileService::setTopicBlocked(const std::string& keyword, bool blocked)
{
	std::string clean = blockedtopics::normalizeKeyword(keyword);
	std::string key = blockedtopics::keywordKey(clean);
	if (key.empty()) return false;
	bool changed = false;
	{
		std::lock_guard<std::mutex> g(m_);
		auto it = blockedTopics_.begin();
		for (; it != blockedTopics_.end(); ++it)
			if (blockedtopics::keywordKey(it->keyword) == key) break;
		if (blocked)
		{
			if (it == blockedTopics_.end())
			{
				if (blockedTopics_.size() >= 500) blockedTopics_.erase(blockedTopics_.begin());
				LocalBlockedTopic t;
				t.keyword = clean;
				blockedTopics_.push_back(std::move(t));
				changed = true;
			}
		}
		else if (it != blockedTopics_.end())
		{
			blockedTopics_.erase(it);
			changed = true;
		}
		if (!changed) return false;
		saveBlockedTopicsLocked();
		version_.fetch_add(1);
		uiVersion_.fetch_add(1);
		if (hasProfileInputsLocked())
		{
			recGen_.fetch_add(1);
			pid_t rp = recChild_.load();
			if (rp > 0) kill(rp, SIGTERM);
			recWant_ = true;
			recWantForce_ = true;
			recWantFresh_ = false;
		}
	}
	if (changed) btLog("profile: topic %s '%s'", blocked ? "blocked" : "unblocked", clean.c_str());
	return changed;
}

bool LocalProfileService::toggleSubscription(const std::string& channelId, const std::string& title)
{
	if (!validChannelId(channelId)) return false;
	bool now = false;
	{
		std::lock_guard<std::mutex> g(m_);
		bool removed = false;
		for (auto it = subs_.begin(); it != subs_.end(); ++it)
		{
			if (it->channelId != channelId) continue;
			subs_.erase(it);
			removed = true;
			break;
		}
		if (!removed)
		{
			if (subs_.size() >= MAX_SUBS) return false;
			LocalSubInfo s;
			s.channelId = channelId;
			s.title = title.empty() ? channelId : profSanitize(title);
			s.url = "https://www.youtube.com/channel/" + channelId;
			subs_.push_back(std::move(s));
			sortSubsAlphabetical(subs_);
			now = true;
		}
		saveSubsLocked();
		version_.fetch_add(1);
		recGen_.fetch_add(1);
		pid_t rp = recChild_.load();
		if (rp > 0) kill(rp, SIGTERM);
		clearRecsLocked();
		if (hasProfileInputsLocked())
		{
			recWant_ = true;
			recWantForce_ = true;
			recWantFresh_ = false;
		}
		uiVersion_.fetch_add(1);
		btLog("profile: local subscription %s %s", now ? "added" : "removed", channelId.c_str());
	}
	return now;
}

std::vector<LocalHistoryInfo> LocalProfileService::history() const
{
	std::lock_guard<std::mutex> g(m_);
	return hist_;
}

std::vector<YtItem> LocalProfileService::subscriptionItems() const
{
	std::lock_guard<std::mutex> g(m_);
	std::vector<YtItem> out;
	out.reserve(subs_.size());
	for (const auto& s : subs_)
	{
		YtItem it;
		it.isChannel = true;
		it.channelId = s.channelId;
		it.title = s.title.empty() ? s.channelId : s.title;
		it.channel = it.title;
		it.subscribers = "Subscribed locally";
		out.push_back(std::move(it));
	}
	return out;
}

std::vector<YtItem> LocalProfileService::subscriptionFeed() const
{
	std::lock_guard<std::mutex> g(m_);
	return subFeed_;
}

long long LocalProfileService::subFeedBuiltAt() const
{
	std::lock_guard<std::mutex> g(m_);
	return subFeedBuiltAt_;
}

std::vector<YtItem> LocalProfileService::recommendations() const
{
	std::lock_guard<std::mutex> g(m_);
	return recs_;
}

std::vector<LocalHomeTopic> LocalProfileService::homeTopics() const
{
	std::lock_guard<std::mutex> g(m_);
	return homeTopics_;
}

std::vector<std::string> LocalProfileService::shortsSeedIds(size_t max) const
{
	std::vector<std::string> out;
	if (max == 0) return out;
	std::lock_guard<std::mutex> g(m_);
	std::unordered_set<std::string> subscribed;
	for (const auto& s : subs_) subscribed.insert(s.channelId);
	std::unordered_set<std::string> seen;
	auto blockedCid = [&](const std::string& cid) {
		if (cid.empty()) return false;
		for (const auto& b : blocked_) if (b.channelId == cid) return true;
		return false;
	};
	auto add = [&](const std::string& id) {
		if (out.size() < max && btValidVideoId(id) && seen.insert(id).second) out.push_back(id);
	};
	// Prefer recent watched videos from subscribed channels, then recent history, then recommendations.
	size_t subCap = std::max<size_t>(1, max / 2);
	for (const auto& h : hist_)
	{
		if (out.size() >= subCap) break;
		if (!h.channelId.empty() && subscribed.count(h.channelId) && !blockedCid(h.channelId)) add(h.videoId);
	}
	for (const auto& h : hist_)
	{
		if (out.size() >= max) break;
		if (!blockedCid(h.channelId)) add(h.videoId);
	}
	for (const auto& r : recs_)
	{
		if (out.size() >= max) break;
		if (!blockedCid(r.channelId)) add(r.videoId);
	}
	return out;
}

// ------------------------- persistence -------------------------

void LocalProfileService::loadSubsLocked()
{
	subs_.clear();
	std::ifstream f(stateDir_ + "/imported_subs.tsv");
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		auto p = splitTabs(line);
		if (p.size() < 3 || !validChannelId(p[0])) continue;
		bool dup = false;
		for (const auto& s : subs_) if (s.channelId == p[0]) { dup = true; break; }
		if (dup) continue;
		LocalSubInfo s;
		s.channelId = p[0];
		s.title = p[1].empty() ? p[0] : p[1].substr(0, 200);
		s.url = p[2].substr(0, 300);
		subs_.push_back(std::move(s));
		if (subs_.size() >= MAX_SUBS) break;
	}
	sortSubsAlphabetical(subs_);
}

void LocalProfileService::loadBlockedLocked()
{
	blocked_.clear();
	std::ifstream f(stateDir_ + "/blocked_channels.tsv");
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		auto p = splitTabs(line);
		if (p.size() < 1 || !validChannelId(p[0])) continue;
		bool dup = false;
		for (const auto& b : blocked_) if (b.channelId == p[0]) { dup = true; break; }
		if (dup) continue;
		LocalBlockedChannel b;
		b.channelId = p[0];
		b.title = p.size() >= 2 && !p[1].empty() ? profSanitizeText(p[1], 200) : p[0];
		blocked_.push_back(std::move(b));
		if (blocked_.size() >= 2000) break;
	}
}

void LocalProfileService::saveBlockedLocked() const
{
	std::string data = "# BananaTube blocked channels\n";
	for (const auto& b : blocked_)
		data += profSanitize(b.channelId) + "\t" + profSanitize(b.title) + "\n";
	if (!writeFileAtomic(stateDir_ + "/blocked_channels.tsv", data))
		btLog("profile: could not write blocked_channels.tsv");
}

void LocalProfileService::loadBlockedTopicsLocked()
{
	blockedTopics_.clear();
	std::ifstream f(stateDir_ + "/blocked_topics.tsv");
	std::string line;
	std::unordered_set<std::string> seen;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		std::string keyword = blockedtopics::normalizeKeyword(line);
		std::string key = blockedtopics::keywordKey(keyword);
		if (key.empty() || !seen.insert(key).second) continue;
		LocalBlockedTopic t;
		t.keyword = std::move(keyword);
		blockedTopics_.push_back(std::move(t));
		if (blockedTopics_.size() >= 500) break;
	}
}

void LocalProfileService::saveBlockedTopicsLocked() const
{
	std::string data = "# BananaTube blocked topics\n";
	for (const auto& t : blockedTopics_)
		data += profSanitize(t.keyword) + "\n";
	if (!writeFileAtomic(stateDir_ + "/blocked_topics.tsv", data))
		btLog("profile: could not write blocked_topics.tsv");
}

void LocalProfileService::loadHistoryLocked()
{
	hist_.clear();
	std::ifstream f(stateDir_ + "/imported_history.tsv");
	std::string line;
	while (std::getline(f, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		auto p = splitTabs(line);
		if (p.size() < 5 || !btValidVideoId(p[0])) continue;
		LocalHistoryInfo h;
		h.videoId = p[0];
		h.watchedAt = atoll(p[1].c_str());
		h.title = p[2].substr(0, 300);
		h.channel = p[3].substr(0, 200);
		h.channelId = p[4].substr(0, 40);
		bool dup = false;
		for (auto& ex : hist_)
		{
			if (ex.videoId != h.videoId) continue;
			if (h.watchedAt > ex.watchedAt)
			{
				if (h.title.empty()) h.title = ex.title;
				if (h.channel.empty()) h.channel = ex.channel;
				if (h.channelId.empty()) h.channelId = ex.channelId;
				ex = h;
			}
			dup = true;
			break;
		}
		if (!dup) hist_.push_back(std::move(h));
		if (hist_.size() >= MAX_HIST * 2) break;
	}
	std::stable_sort(hist_.begin(), hist_.end(), [](const LocalHistoryInfo& a, const LocalHistoryInfo& b) {
		return a.watchedAt > b.watchedAt;
	});
	if (hist_.size() > MAX_HIST) hist_.resize(MAX_HIST);
}

bool LocalProfileService::saveSubsLocked() const
{
	std::string data = "# BananaTube imported YouTube subscriptions\n";
	for (const auto& s : subs_)
		data += profSanitize(s.channelId) + "\t" + profSanitize(s.title) + "\t" + profSanitize(s.url) + "\n";
	bool ok = writeFileAtomic(stateDir_ + "/imported_subs.tsv", data);
	if (!ok) btLog("profile: could not write imported_subs.tsv");
	return ok;
}

bool LocalProfileService::saveHistoryLocked() const
{
	std::string data = "# BananaTube imported YouTube watch history\n";
	for (const auto& h : hist_)
		data += profSanitize(h.videoId) + "\t" + std::to_string(h.watchedAt) + "\t" + profSanitize(h.title) + "\t" +
		        profSanitize(h.channel) + "\t" + profSanitize(h.channelId) + "\n";
	bool ok = writeFileAtomic(stateDir_ + "/imported_history.tsv", data);
	if (!ok) btLog("profile: could not write imported_history.tsv");
	return ok;
}

static bool feedFileHasFormat(const std::string& path, const char* token)
{
	std::ifstream f(path);
	std::string line;
	if (!std::getline(f, line)) return false;
	if (!line.empty() && line.back() == '\r') line.pop_back();
	return line.find(token) != std::string::npos;
}

void LocalProfileService::loadRecsLocked()
{
	const std::string path = stateDir_ + "/recommended.tsv";
	// v2 Home feeds exclude Shorts; ignore older caches so the helper rebuilds them first.
	if (!feedFileHasFormat(path, "format=2"))
	{
		recs_.clear();
		recBuiltAt_ = 0;
		return;
	}
	loadFeedFile(path, recs_, recBuiltAt_);
}

void LocalProfileService::loadHomeTopicsLocked()
{
	const std::string path = stateDir_ + "/home_topics.tsv";
	if (!feedFileHasFormat(path, "format=2"))
	{
		homeTopics_.clear();
		homeTopicsBuiltAt_ = 0;
		return;
	}
	loadHomeTopicsFile(path, homeTopics_, homeTopicsBuiltAt_);
}

void LocalProfileService::loadSubFeedLocked()
{
	loadFeedFile(stateDir_ + "/subscription_feed.tsv", subFeed_, subFeedBuiltAt_, &subFeedDurations_);
}

void LocalProfileService::clearRecsLocked()
{
	recs_.clear();
	recBuiltAt_ = 0;
	homeTopics_.clear();
	homeTopicsBuiltAt_ = 0;
	subFeed_.clear();
	subFeedBuiltAt_ = 0;
	subFeedDurations_ = false;
	recError_.clear();
	unlink((stateDir_ + "/recommended.tsv").c_str());
	unlink((stateDir_ + "/recommended.tsv.tmp").c_str());
	unlink((stateDir_ + "/home_topics.tsv").c_str());
	unlink((stateDir_ + "/home_topics.tsv.tmp").c_str());
	unlink((stateDir_ + "/subscription_feed.tsv").c_str());
	unlink((stateDir_ + "/subscription_feed.tsv.tmp").c_str());
	unlink((stateDir_ + "/rss_cache.json").c_str());
	unlink((stateDir_ + "/rss_cache.json.tmp").c_str());
	unlink((stateDir_ + "/related_cache.json").c_str());
	unlink((stateDir_ + "/related_cache.json.tmp").c_str());
	unlink((stateDir_ + "/video_meta_cache.json").c_str());
	unlink((stateDir_ + "/video_meta_cache.json.tmp").c_str());
	recVersion_.fetch_add(1);
}

void LocalProfileService::requestBuildRestartLocked(bool fresh)
{
	if (!hasProfileInputsLocked()) return;
	recGen_.fetch_add(1);
	pid_t rp = recChild_.load();
	if (rp > 0) kill(rp, SIGTERM);
	recError_.clear();
	recWant_ = true;
	recWantForce_ = true;
	if (fresh) recWantFresh_ = true;
}

bool LocalProfileService::mergeUploadLocked(const std::string& previewSubs, const std::string& previewHist,
                                            const std::string& message)
{
	if (validPreviewName(previewSubs, "import_subs_"))
	{
		struct stat pst{};
		if (lstat((stateDir_ + "/" + previewSubs).c_str(), &pst) == 0 && S_ISREG(pst.st_mode))
		{
			std::ifstream f(stateDir_ + "/" + previewSubs);
			if (f)
			{
				std::vector<LocalSubInfo> incoming;
				std::string line;
				while (std::getline(f, line))
				{
					if (!line.empty() && line.back() == '\r') line.pop_back();
					if (line.empty()) continue;
					auto p = splitTabs(line);
					if (p.size() < 3 || !validChannelId(p[0])) continue;
					LocalSubInfo s;
					s.channelId = p[0];
					s.title = p[1].empty() ? p[0] : p[1].substr(0, 200);
					s.url = p[2].substr(0, 300);
					incoming.push_back(std::move(s));
					if (incoming.size() >= MAX_SUBS) break;
				}
				if (!incoming.empty())
				{
					subs_ = std::move(incoming);
					sortSubsAlphabetical(subs_);
					saveSubsLocked();
				}
			}
		}
		unlink((stateDir_ + "/" + previewSubs).c_str());
	}
	if (validPreviewName(previewHist, "import_hist_"))
	{
		struct stat pst{};
		if (lstat((stateDir_ + "/" + previewHist).c_str(), &pst) == 0 && S_ISREG(pst.st_mode))
		{
			std::ifstream f(stateDir_ + "/" + previewHist);
			if (f)
			{
				std::string line;
				while (std::getline(f, line))
				{
					if (!line.empty() && line.back() == '\r') line.pop_back();
					if (line.empty()) continue;
					auto p = splitTabs(line);
					if (p.size() < 5 || !btValidVideoId(p[0])) continue;
					LocalHistoryInfo h;
					h.videoId = p[0];
					h.watchedAt = atoll(p[1].c_str());
					h.title = p[2].substr(0, 300);
					h.channel = p[3].substr(0, 200);
					h.channelId = p[4].substr(0, 40);
					bool found = false;
					for (auto& ex : hist_)
					{
						if (ex.videoId != h.videoId) continue;
						found = true;
						if (h.watchedAt > ex.watchedAt)
						{
							if (h.title.empty()) h.title = ex.title;
							if (h.channel.empty()) h.channel = ex.channel;
							if (h.channelId.empty()) h.channelId = ex.channelId;
							ex = h;
						}
						else if (ex.watchedAt == h.watchedAt && ex.title.empty() && !h.title.empty())
						{
							ex.title = h.title;
							ex.channel = h.channel;
							ex.channelId = h.channelId;
						}
						break;
					}
					if (!found) hist_.push_back(std::move(h));
				}
				std::stable_sort(hist_.begin(), hist_.end(), [](const LocalHistoryInfo& a, const LocalHistoryInfo& b) {
					return a.watchedAt > b.watchedAt;
				});
				if (hist_.size() > MAX_HIST) hist_.resize(MAX_HIST);
				saveHistoryLocked();
			}
		}
		unlink((stateDir_ + "/" + previewHist).c_str());
	}
	lastImportMessage_ = profSanitizeText(message.empty() ? "Import complete" : message, 300);
	version_.fetch_add(1);
	recGen_.fetch_add(1);
	pid_t rp = recChild_.load();
	if (rp > 0) kill(rp, SIGTERM);
	clearRecsLocked();
	recWant_ = true;
	recWantForce_ = true;
	recWantFresh_ = false;
	btLog("profile: imported subs=%zu history=%zu (%s)", subs_.size(), hist_.size(), lastImportMessage_.c_str());
	return true;
}

void LocalProfileService::removePreviews()
{
	DIR* d = opendir(stateDir_.c_str());
	if (!d) return;
	while (dirent* e = readdir(d))
	{
		std::string n = e->d_name;
		if (n.compare(0, 12, "import_subs_") == 0 || n.compare(0, 12, "import_hist_") == 0)
		{
			if (n.find(".tmp") != std::string::npos || n.find(".tsv") != std::string::npos)
				unlink((stateDir_ + "/" + n).c_str());
		}
	}
	closedir(d);
}

void LocalProfileService::clearImportedHistory()
{
	std::lock_guard<std::mutex> g(m_);
	hist_.clear();
	unlink((stateDir_ + "/imported_history.tsv").c_str());
	version_.fetch_add(1);
	uiVersion_.fetch_add(1);
	btLog("profile: cleared imported history");
}

bool LocalProfileService::removeImportedHistory(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return false;
	std::lock_guard<std::mutex> g(m_);
	bool removed = false;
	for (auto it = hist_.begin(); it != hist_.end();)
	{
		if (it->videoId == videoId) { it = hist_.erase(it); removed = true; }
		else ++it;
	}
	if (!removed) return false;
	if (hist_.empty()) unlink((stateDir_ + "/imported_history.tsv").c_str());
	else saveHistoryLocked();
	version_.fetch_add(1);
	uiVersion_.fetch_add(1);
	btLog("profile: removed imported history item");
	return true;
}

void LocalProfileService::clearAccountHistory()
{
	bool hadRows = false;
	bool cancelSync = false;
	{
		std::lock_guard<std::mutex> g(m_);
		hadRows = accountHistCount_ > 0;
		cancelSync = syncActive_;
		if (cancelSync) cancelAccountSyncLocked();
		unlink((stateDir_ + "/account_history.tsv").c_str());
		unlink((stateDir_ + "/account_history.tsv.tmp").c_str());
		accountHistCount_ = 0;
		syncHist_.clear();
		if (hadRows)
		{
			version_.fetch_add(1);
			if (signedIn_ && hasProfileInputsLocked()) requestBuildRestartLocked();
		}
	}
	if (cancelSync) accountYt_.cancel();
	if (hadRows) btLog("profile: account watch history cleared");
}

void LocalProfileService::forgetAccountHistoryItem(const std::string& videoId)
{
	if (!btValidVideoId(videoId)) return;
	std::lock_guard<std::mutex> g(m_);
	std::vector<LocalHistoryInfo> rows;
	loadAccountHistoryRows(stateDir_ + "/account_history.tsv", rows);
	bool removed = false;
	for (auto it = rows.begin(); it != rows.end();)
	{
		if (it->videoId == videoId) { it = rows.erase(it); removed = true; }
		else ++it;
	}
	for (auto it = syncHist_.begin(); it != syncHist_.end();)
	{
		if (it->videoId == videoId) { it = syncHist_.erase(it); removed = true; }
		else ++it;
	}
	if (!removed) return;
	if (rows.empty())
	{
		unlink((stateDir_ + "/account_history.tsv").c_str());
		unlink((stateDir_ + "/account_history.tsv.tmp").c_str());
		accountHistCount_ = 0;
	}
	else
	{
		std::string content = accountHistoryContent(rows);
		if (writeFileAtomic(stateDir_ + "/account_history.tsv", content)) accountHistCount_ = rows.size();
	}
	btLog("profile: removed account history item from profile");
}

void LocalProfileService::clearImported()
{
	std::lock_guard<std::mutex> g(m_);
	subs_.clear();
	hist_.clear();
	unlink((stateDir_ + "/imported_subs.tsv").c_str());
	unlink((stateDir_ + "/imported_history.tsv").c_str());
	clearRecsLocked();
	recGen_.fetch_add(1);
	pid_t rp = recChild_.load();
	if (rp > 0) kill(rp, SIGTERM);
	recWant_ = false;
	recWantForce_ = false;
	recWantFresh_ = false;
	if (signedIn_ && hasProfileInputsLocked())
	{
		recWant_ = true;
		recWantForce_ = true;
	}
	lastImportMessage_.clear();
	importMessage_.clear();
	importPhase_ = "idle";
	removePreviews();
	version_.fetch_add(1);
	uiVersion_.fetch_add(1);
	btLog("profile: cleared imported data");
}

// ------------------------- importer server -------------------------

void LocalProfileService::startImportSession(int parentPid)
{
	stopImportSession();
	unlink(statusPath_.c_str());
	removePreviews();
	pid_t pid = -1;
	std::string logPath = stateDir_ + "/import_server.log";
	if (!spawnTool(appRoot_, stateDir_, {"server", stateDir_, statusPath_, std::to_string(parentPid)}, logPath, pid))
	{
		std::lock_guard<std::mutex> g(m_);
		serverActive_ = false;
		serverPid_ = -1;
		importPhase_ = "error";
		importMessage_ = "Could not start the local import helper";
		importUrl_.clear();
		uiVersion_.fetch_add(1);
		return;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		serverPid_ = pid;
		serverActive_ = true;
		importPhase_ = "starting";
		importMessage_ = "Starting local upload page...";
		importUrl_.clear();
		importSeq_ = 0;
		uiVersion_.fetch_add(1);
	}
	btLog("profile: import server starting pid=%d", (int)pid);
}

void LocalProfileService::stopImportSession()
{
	pid_t pid = -1;
	{
		std::lock_guard<std::mutex> g(m_);
		if (!serverActive_ && serverPid_ <= 0) return;
		pid = serverPid_;
		serverPid_ = -1;
		serverActive_ = false;
		importPhase_ = "idle";
		importUrl_.clear();
		uiVersion_.fetch_add(1);
	}
	killAndReap(pid);
	unlink(statusPath_.c_str());
	removePreviews();
	btLog("profile: import server stopped");
}

bool LocalProfileService::importSessionActive() const
{
	std::lock_guard<std::mutex> g(m_);
	return serverActive_;
}

bool LocalProfileService::importReady() const
{
	std::lock_guard<std::mutex> g(m_);
	return serverActive_ && importPhase_ == "ready";
}

std::string LocalProfileService::importUrl() const
{
	std::lock_guard<std::mutex> g(m_);
	return importUrl_;
}

std::string LocalProfileService::importPhase() const
{
	std::lock_guard<std::mutex> g(m_);
	return importPhase_;
}

std::string LocalProfileService::importMessage() const
{
	std::lock_guard<std::mutex> g(m_);
	return importMessage_;
}

std::string LocalProfileService::lastImportMessage() const
{
	std::lock_guard<std::mutex> g(m_);
	return lastImportMessage_;
}

void LocalProfileService::readImportStatus()
{
	std::vector<std::pair<std::string, std::string>> kv;
	if (!readKvFile(statusPath_, kv) || kv.empty()) return;
	std::string state = kvGet(kv, "state");
	std::string url = kvGet(kv, "url");
	std::string msg = kvGet(kv, "message");
	std::string seqStr = kvGet(kv, "seq");
	uint64_t seq = (uint64_t)strtoull(seqStr.c_str(), nullptr, 10);
	std::string changed = "";
	{
		std::lock_guard<std::mutex> g(m_);
		if (!serverActive_ && serverPid_ <= 0) return;
		if (!url.empty() && url.size() <= 80 && url.compare(0, 7, "http://") == 0 &&
		    url.find_first_of(" \t\r\n") == std::string::npos && url != importUrl_)
		{
			importUrl_ = url;
			changed = url;
			btLog("profile: import page ready at %s (state=%s)", url.c_str(), state.c_str());
		}
		if (state == "ready")
		{
			if (importPhase_ != "ready")
			{
				importPhase_ = "ready";
				importMessage_ = "Open the address on your phone or PC";
				changed = "ready";
			}
		}
		else if (state == "parsing")
		{
			std::string sm = profSanitizeText(msg.empty() ? "Parsing uploaded file..." : msg, 300);
			if (importPhase_ != "parsing" || importMessage_ != sm)
			{
				importPhase_ = "parsing";
				importMessage_ = sm;
				changed = "parsing";
			}
		}
		else if (state == "error" || state == "ok")
		{
			if (seq > importSeq_)
			{
				importSeq_ = seq;
				if (state == "ok")
				{
					std::string ps = kvGet(kv, "preview_subs");
					std::string ph = kvGet(kv, "preview_history");
					importPhase_ = "ready";
					importMessage_ = profSanitizeText(msg.empty() ? "Import complete" : msg, 300);
					mergeUploadLocked(ps, ph, importMessage_);
				}
				else
				{
					importPhase_ = "error";
					importMessage_ = profSanitizeText(msg.empty() ? "Import failed" : msg, 300);
				}
				changed = "upload";
			}
		}
		if (!changed.empty())
		{
			uiVersion_.fetch_add(1);
		}
	}
	if (!changed.empty()) btLog("profile: import status %s", changed.c_str());
}

// ------------------------- recommendations -------------------------

void LocalProfileService::refreshRecommendations(bool force, bool fresh)
{
	std::lock_guard<std::mutex> g(m_);
	recWant_ = true;
	if (force) recWantForce_ = true;
	if (fresh) recWantFresh_ = true;
	if (fresh && recBuilding_)
	{
		// A manual refresh supersedes an in-flight (possibly cache-only) build so every
		// category gets fresh upload/search data instead of reusing the old cache.
		recGen_.fetch_add(1);
		pid_t rp = recChild_.load();
		if (rp > 0) kill(rp, SIGTERM);
		btLog("profile: restarting recommendation build (fresh refresh)");
	}
}

void LocalProfileService::ignoreCurrentHistoryEdit()
{
	struct stat st{};
	if (stat((stateDir_ + "/history.tsv").c_str(), &st) != 0) return;
	std::lock_guard<std::mutex> g(m_);
	ignoredHistoryMtime_ = (long long)st.st_mtime;
}

void LocalProfileService::runRecommendationTool(uint64_t gen, bool accountMode, bool fresh)
{
	pid_t pid = -1;
	std::string err;
	std::vector<YtItem> loaded, loadedFeed;
	std::vector<LocalHomeTopic> loadedTopics;
	long long built = 0, feedBuilt = 0, topicsBuilt = 0;
	bool feedDurations = false;
	std::vector<std::string> toolArgs = {"recommend", stateDir_};
	if (accountMode) toolArgs.push_back("--account");
	if (fresh) toolArgs.push_back("--refresh");
	if (gen != recGen_.load())
	{
		// A newer manual/fresh build superseded this one before it spawned the helper.
	}
	else if (!spawnTool(appRoot_, stateDir_, toolArgs, stateDir_ + "/profile_tool.log", pid))
		err = "Could not start subscription feed helper";
	else
	{
		recChild_.store(pid);
		int st = 0;
		for (;;)
		{
			pid_t r = waitpid(pid, &st, 0);
			if (r == pid) break;
			if (r < 0 && errno == EINTR) continue;
			break;
		}
		recChild_.store(0);
		if (gen == recGen_.load() && WIFEXITED(st) && WEXITSTATUS(st) == 0)
		{
			bool recOk = loadFeedFile(stateDir_ + "/recommended.tsv", loaded, built);
			bool feedOk = loadFeedFile(stateDir_ + "/subscription_feed.tsv", loadedFeed, feedBuilt, &feedDurations);
			bool topicsOk = loadHomeTopicsFile(stateDir_ + "/home_topics.tsv", loadedTopics, topicsBuilt);
			if (!recOk || !feedOk || !topicsOk) err = "Could not read recommendation feeds";
		}
		else if (gen == recGen_.load())
		{
			err = "Could not build subscriptions feed";
		}
	}
	size_t builtN = loaded.size(), feedN = loadedFeed.size(), topicsN = loadedTopics.size();
	{
		std::lock_guard<std::mutex> g(m_);
		if (gen == recGen_.load())
		{
			if (!err.empty())
			{
				recError_ = err;
				btLog("profile: %s", err.c_str());
			}
			else
			{
				long long now = (long long)time(nullptr);
				recs_ = std::move(loaded);
				recBuiltAt_ = built > 0 ? built : now;
				homeTopics_ = std::move(loadedTopics);
				homeTopicsBuiltAt_ = topicsBuilt > 0 ? topicsBuilt : now;
				subFeed_ = std::move(loadedFeed);
				subFeedBuiltAt_ = feedBuilt > 0 ? feedBuilt : now;
				subFeedDurations_ = feedDurations;
				recError_.clear();
				btLog("profile: For You built (%zu items), subscription feed built (%zu items), %zu personal topics (account=%d%s)",
				      builtN, feedN, topicsN, accountMode ? 1 : 0, fresh ? ", fresh" : "");
			}
		}
		else
		{
			btLog("profile: discarded stale feed build");
		}
		recBuilding_ = false;
		recVersion_.fetch_add(1);
		uiVersion_.fetch_add(1);
	}
}

void LocalProfileService::startRecIfNeeded()
{
	bool needJoin = false;
	{
		std::lock_guard<std::mutex> g(m_);
		if (recThread_.joinable() && !recBuilding_) needJoin = true;
	}
	if (needJoin) recThread_.join();
	bool start = false;
	bool accountMode = false;
	bool fresh = false;
	{
		std::lock_guard<std::mutex> g(m_);
		if (!recWant_ || recBuilding_ || stop_) return;
		bool should = false;
		if (recWantForce_) should = true;
		else
		{
			long long now = (long long)time(nullptr);
			bool recStale = recs_.empty() || recBuiltAt_ <= 0 || homeTopicsBuiltAt_ <= 0 ||
			                now - recBuiltAt_ > REC_STALE_SEC || accountFilesNewerThanRecLocked();
			bool feedStale = !subs_.empty() &&
			                 (subFeedBuiltAt_ <= 0 || now - subFeedBuiltAt_ > SUB_FEED_STALE_SEC || !subFeedDurations_);
			should = recStale || feedStale;
		}
		fresh = recWantFresh_;
		recWant_ = false;
		recWantForce_ = false;
		recWantFresh_ = false;
		if (should && hasProfileInputsLocked())
		{
			recBuilding_ = true;
			recError_.clear();
			recAttemptAt_ = (long long)time(nullptr);
			recVersion_.fetch_add(1);
			accountMode = signedIn_;
			start = true;
		}
	}
	if (start)
	{
		uint64_t gen = recGen_.load();
		recThread_ = std::thread([this, gen, accountMode, fresh] { runRecommendationTool(gen, accountMode, fresh); });
	}
}

void LocalProfileService::pollAccountSync()
{
	std::lock_guard<std::mutex> g(m_);
	if (!signedIn_ || syncPaused_)
	{
		if (syncActive_ || syncWant_)
		{
			cancelAccountSyncLocked();
			accountYt_.cancel();
		}
		return;
	}
	if (!syncActive_)
	{
		if (!syncWant_) return;
		syncWant_ = false;
		bool forced = syncWantForce_;
		syncFresh_ = syncWantForce_ && syncWantFresh_;
		syncWantForce_ = false;
		syncWantFresh_ = false;
		syncActive_ = true;
		syncPhase_ = ACCT_CHANNELS;
		syncReqId_ = 0;
		syncPages_ = 0;
		syncStartMs_ = btNowMs();
		syncChannelsOk_ = false;
		syncHistoryOk_ = false;
		syncSubs_.clear();
		syncHist_.clear();
		syncReqId_ = accountYt_.accountBrowse("FEchannels");
		btLog("profile: account sync started%s", forced ? " (refresh)" : "");
		return;
	}
	if (syncReqId_ == 0)
	{
		cancelAccountSyncLocked();
		return;
	}
	if (syncStartMs_ > 0 && btNowMs() - syncStartMs_ > 60000)
	{
		btLog("profile: account sync timed out");
		cancelAccountSyncLocked();
		accountYt_.cancel();
		return;
	}
	if (accountYt_.resultId() != syncReqId_) return;
	YouTubeService::Status st = accountYt_.status();
	if (st != YouTubeService::Ready && st != YouTubeService::Failed) return;
	bool ok = st == YouTubeService::Ready;
	std::string err = ok ? std::string() : accountYt_.error();
	YtPage page;
	if (ok) page = accountYt_.page();
	syncReqId_ = 0;
	if (syncPhase_ == ACCT_CHANNELS)
	{
		if (ok)
		{
			syncChannelsOk_ = true;
			for (const auto& it : page.items)
			{
				if (!it.isChannel || !validChannelId(it.channelId)) continue;
				bool dup = false;
				for (const auto& ex : syncSubs_)
					if (ex.channelId == it.channelId) { dup = true; break; }
				if (dup) continue;
				LocalSubInfo s;
				s.channelId = it.channelId;
				s.title = profSanitizeText(it.title.empty() ? it.channelId : it.title, 200);
				s.url = "https://www.youtube.com/channel/" + s.channelId;
				syncSubs_.push_back(std::move(s));
				if (syncSubs_.size() >= MAX_SUBS) break;
			}
			if (!page.continuation.empty() && syncSubs_.size() < MAX_SUBS && syncPages_ < 4)
			{
				syncPages_++;
				syncReqId_ = accountYt_.accountBrowse("FEchannels", page.continuation);
				return;
			}
		}
		else
		{
			btLog("profile: account subscriptions sync failed: %s", err.c_str());
		}
		syncPages_ = 0;
		syncPhase_ = ACCT_HISTORY;
		syncReqId_ = accountYt_.accountBrowse("FEhistory");
		return;
	}
	if (syncPhase_ == ACCT_HISTORY)
	{
		if (ok)
		{
			syncHistoryOk_ = true;
			for (const auto& it : page.items)
			{
				if (it.isChannel || it.isPlaylist || !btValidVideoId(it.videoId)) continue;
				bool dup = false;
				for (const auto& ex : syncHist_)
					if (ex.videoId == it.videoId) { dup = true; break; }
				if (dup) continue;
				LocalHistoryInfo h;
				h.videoId = it.videoId;
				h.title = profSanitizeText(it.title.empty() ? it.videoId : it.title, 300);
				h.channel = profSanitizeText(it.channel, 200);
				h.channelId = validChannelId(it.channelId) ? it.channelId : "";
				syncHist_.push_back(std::move(h));
				if (syncHist_.size() >= 150) break;
			}
			if (!page.continuation.empty() && syncHist_.size() < 150 && syncPages_ < 12)
			{
				syncPages_++;
				syncReqId_ = accountYt_.accountBrowse("FEhistory", page.continuation);
				return;
			}
		}
		else
		{
			btLog("profile: account history sync failed: %s", err.c_str());
		}
		finishAccountSyncLocked();
		return;
	}
	cancelAccountSyncLocked();
}

void LocalProfileService::finishAccountSyncLocked()
{
	bool channelsOk = syncChannelsOk_;
	bool historyOk = syncHistoryOk_;
	bool fresh = syncFresh_;
	std::vector<LocalSubInfo> newSubs = std::move(syncSubs_);
	std::vector<LocalHistoryInfo> newHist = std::move(syncHist_);
	cancelAccountSyncLocked();
	bool changed = false;
	long long now = (long long)time(nullptr);
	if (channelsOk)
	{
		std::string content = accountSubsContent(newSubs);
		std::string old;
		bool hasOld = readWholeFile(stateDir_ + "/account_subs.tsv", old);
		bool saved = true;
		if (!hasOld || old != content)
		{
			if (writeFileAtomic(stateDir_ + "/account_subs.tsv", content)) changed = true;
			else
			{
				saved = false;
				btLog("profile: could not write account_subs.tsv");
			}
		}
		if (saved)
		{
			accountSubs_ = newSubs;
			sortSubsAlphabetical(accountSubs_);
			accountSubsCount_ = accountSubs_.size();
		}
	}
	if (historyOk)
	{
		std::vector<LocalHistoryInfo> oldRows;
		loadAccountHistoryRows(stateDir_ + "/account_history.tsv", oldRows);
		std::unordered_map<std::string, std::pair<int, long long>> oldPos;
		for (size_t i = 0; i < oldRows.size(); i++) oldPos[oldRows[i].videoId] = {(int)i, oldRows[i].watchedAt};
		for (size_t i = 0; i < newHist.size(); i++)
		{
			auto it = oldPos.find(newHist[i].videoId);
			if (it != oldPos.end() && it->second.first == (int)i && it->second.second > 0)
				newHist[i].watchedAt = it->second.second;
			else
				newHist[i].watchedAt = std::max<long long>(1, now - (long long)i * 1800);
		}
		std::string content = accountHistoryContent(newHist);
		std::string old;
		bool hasOld = readWholeFile(stateDir_ + "/account_history.tsv", old);
		if (!hasOld || old != content)
		{
			if (writeFileAtomic(stateDir_ + "/account_history.tsv", content))
			{
				accountHistCount_ = newHist.size();
				changed = true;
			}
			else btLog("profile: could not write account_history.tsv");
		}
		else accountHistCount_ = newHist.size();
	}
	btLog("profile: account sync done subs=%zu history=%zu changed=%d", accountSubsCount_, accountHistCount_,
	      changed ? 1 : 0);
	if (changed)
	{
		version_.fetch_add(1);
		requestBuildRestartLocked(fresh);
	}
	else if (accountFilesNewerThanRecLocked())
	{
		requestBuildRestartLocked(fresh);
	}
}

void LocalProfileService::poll(bool importScreenOpen, bool homeBrowsing)
{
	if (!importScreenOpen)
	{
		bool active = false;
		{
			std::lock_guard<std::mutex> g(m_);
			active = serverActive_;
		}
		if (active) readImportStatus();
		stopImportSession();
	}
	else
	{
		bool active = false;
		pid_t pid = -1;
		{
			std::lock_guard<std::mutex> g(m_);
			active = serverActive_;
			pid = serverPid_;
		}
		if (active && pid > 0)
		{
			int st = 0;
			pid_t r = waitpid(pid, &st, WNOHANG);
			if (r == pid)
			{
				std::lock_guard<std::mutex> g(m_);
				if (serverPid_ == pid) serverPid_ = -1;
				if (serverActive_)
				{
					serverActive_ = false;
					importPhase_ = "error";
					importMessage_ = "Local upload helper stopped";
					importUrl_.clear();
					uiVersion_.fetch_add(1);
					btLog("profile: import server exited (%d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
				}
			}
		}
		readImportStatus();
	}
	pollAccountSync();
	pollAccountSubscription();
	if (homeBrowsing)
	{
		// Learn from videos played / liked on this device too, without rebuilding after every single
		// play: refresh when local history or the liked/saved library changed since the last build,
		// at most every 5 minutes (30 minutes after a failed build). A feed "Mark as watched" edit is
		// ignored (ignoredHistoryMtime_) so marking several videos in a row does not rebuild; the
		// explicit refresh buttons still do.
		std::lock_guard<std::mutex> g(m_);
		if (!recWant_ && !recBuilding_ && recBuiltAt_ > 0 && hasProfileInputsLocked())
		{
			long long now = (long long)time(nullptr);
			bool localChanged = false;
			for (const char* name : {"/history.tsv", "/library.tsv"})
			{
				struct stat st{};
				long long floorMtime = recBuiltAt_ + 1;
				if (strcmp(name, "/history.tsv") == 0) floorMtime = std::max(floorMtime, ignoredHistoryMtime_);
				if (stat((stateDir_ + name).c_str(), &st) == 0 && (long long)st.st_mtime > floorMtime)
				{
					localChanged = true;
					break;
				}
			}
			long long lastTry = std::max(recBuiltAt_, recAttemptAt_);
			long long cooldown = recError_.empty() ? 300 : 1800;
			if (localChanged && now - lastTry >= cooldown)
			{
				recWant_ = true;
				recWantForce_ = true;
				recWantFresh_ = false;
				btLog("profile: local watch/library changed; refreshing recommendations");
			}
		}
	}
	startRecIfNeeded();
}
