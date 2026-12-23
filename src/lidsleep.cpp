// BananaOS lid-sleep guard (see lidsleep.h). The rules match bananad's config reader and Banana
// Player's launcher-side undo so both sides agree on what was written and how to restore it.
#include "lidsleep.h"
#include "common.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#ifdef __linux__
#include <linux/input.h>
#endif

namespace
{

std::string lidRunDir()
{
	const char* e = getenv("BT_LID_RUN_DIR");
	return e && *e ? e : "/run/banana";
}

// Test override: a folder holding etc.conf and data.conf. In that mode bananad is not poked.
std::string lidConfDir()
{
	const char* e = getenv("BT_BANANAD_CONF");
	return e && *e ? e : "";
}

std::string lidEtcConf() { return lidConfDir().empty() ? "/etc/banana/bananad.conf" : lidConfDir() + "/etc.conf"; }
std::string lidDataConf() { return lidConfDir().empty() ? "/data/banana/bananad.conf" : lidConfDir() + "/data.conf"; }
bool lidFakeMode() { return !lidConfDir().empty(); }

std::string lidTrim(const std::string& s)
{
	size_t a = 0, b = s.size();
	while (a < b && (unsigned char)s[a] <= ' ') a++;
	while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
	return s.substr(a, b - a);
}

bool lidSlurp(const std::string& path, std::string& out)
{
	out.clear();
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
	fclose(f);
	return true;
}

bool lidWriteDurable(const std::string& path, const std::string& text, unsigned mode = 0644)
{
	std::string tmp = path + ".tmp";
	int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
	if (fd < 0) return false;
	fchmod(fd, (mode_t)mode);
	size_t off = 0;
	bool ok = true;
	while (off < text.size())
	{
		ssize_t n = write(fd, text.data() + off, text.size() - off);
		if (n <= 0) { ok = false; break; }
		off += (size_t)n;
	}
	if (ok && fsync(fd) != 0) ok = false;
	if (close(fd) != 0) ok = false;
	if (!ok || rename(tmp.c_str(), path.c_str()) != 0)
	{
		unlink(tmp.c_str());
		return false;
	}
	size_t slash = path.rfind('/');
	std::string dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : path.substr(0, slash));
	int dfd = open(dir.c_str(), O_RDONLY);
	if (dfd >= 0)
	{
		fsync(dfd);
		close(dfd);
	}
	return true;
}

unsigned lidModeOf(const std::string& path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 ? (unsigned)(st.st_mode & 07777) : 0644u;
}

void lidPokeBananad()
{
	if (lidFakeMode()) return;
	DIR* d = opendir("/proc");
	if (!d) return;
	while (dirent* e = readdir(d))
	{
		if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
		char path[320], comm[32] = "";
		snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
		if (FILE* f = fopen(path, "r"))
		{
			if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
			fclose(f);
		}
		if (strcmp(comm, "bananad") == 0) kill(atoi(e->d_name), SIGHUP);
	}
	closedir(d);
}

bool lidAskBananadSleep()
{
	if (lidFakeMode()) return false;
	struct stat st;
	if (stat(lidRunDir().c_str(), &st) != 0) return false;
	std::string p = lidRunDir() + "/sleep-now";
	FILE* f = fopen(p.c_str(), "w");
	if (!f) return false;
	fclose(f);
	lidPokeBananad();
	return true;
}

struct LidLine { size_t at, len; };

std::vector<LidLine> lidLinesOf(const std::string& text)
{
	std::vector<LidLine> out;
	size_t at = 0;
	while (at < text.size())
	{
		size_t nl = text.find('\n', at);
		if (nl == std::string::npos) nl = text.size();
		out.push_back({at, nl - at});
		at = nl + 1;
	}
	return out;
}

bool lidIsLine(const std::string& line, std::string* value = nullptr)
{
	if (line.empty() || line[0] == '#') return false;
	size_t eq = line.find('=');
	if (eq == std::string::npos) return false;
	if (lidTrim(line.substr(0, eq)) != "lid_sleep") return false;
	if (value) *value = lidTrim(line.substr(eq + 1));
	return true;
}

int lidLastLine(const std::string& text, const std::vector<LidLine>& lines)
{
	int last = -1;
	for (size_t i = 0; i < lines.size(); i++)
		if (lidIsLine(text.substr(lines[i].at, lines[i].len))) last = (int)i;
	return last;
}

bool lidSleepIn(const std::string& conf, bool& found)
{
	found = false;
	bool on = false;
	std::vector<LidLine> lines = lidLinesOf(conf);
	for (const auto& l : lines)
	{
		std::string v;
		if (!lidIsLine(conf.substr(l.at, l.len), &v)) continue;
		found = true;
		on = (v == "yes" || v == "1");
	}
	return on;
}

bool lidSleepEffective(const std::string& etcConf, const std::string& dataConf)
{
	bool on = true, found = false;
	bool e = lidSleepIn(etcConf, found);
	if (found) on = e;
	bool d = lidSleepIn(dataConf, found);
	if (found) on = d;
	return on;
}

struct LidNote
{
	std::string mode, conf, was, wrote;
	bool nl = false;
};

std::string lidNoteText(const LidNote& n)
{
	return "mode=" + n.mode + "\nconf=" + n.conf + "\nwas=" + n.was + "\nwrote=" + n.wrote + "\nnl=" + (n.nl ? "1" : "0") + "\n";
}

bool lidParseNote(const std::string& text, LidNote& n)
{
	n = LidNote{};
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line))
	{
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "mode") n.mode = v;
		else if (k == "conf") n.conf = v;
		else if (k == "was") n.was = v;
		else if (k == "wrote") n.wrote = v;
		else if (k == "nl") n.nl = (v == "1");
	}
	return (n.mode == "changed" || n.mode == "added" || n.mode == "created") && !n.wrote.empty() && !n.conf.empty();
}

std::string lidSleepOff(const std::string& data, bool exists, LidNote& note)
{
	const std::string wrote = "lid_sleep = no";
	note.wrote = wrote;
	note.mode.clear();
	note.was.clear();
	note.nl = false;
	std::vector<LidLine> lines = lidLinesOf(data);
	int i = lidLastLine(data, lines);
	if (i >= 0)
	{
		note.mode = "changed";
		note.was = data.substr(lines[i].at, lines[i].len);
		return data.substr(0, lines[i].at) + wrote + data.substr(lines[i].at + lines[i].len);
	}
	note.mode = exists ? "added" : "created";
	note.nl = !data.empty() && data.back() != '\n';
	return data + (note.nl ? "\n" : "") + wrote + "\n";
}

enum class LidRestore { Write, Remove, Skip };

LidRestore lidRestoreApply(const std::string& data, bool exists, const LidNote& note, std::string& out)
{
	out.clear();
	if (!exists) return LidRestore::Skip;
	std::vector<LidLine> lines = lidLinesOf(data);
	int i = lidLastLine(data, lines);
	if (i < 0 || data.compare(lines[i].at, lines[i].len, note.wrote) != 0 || lines[i].len != note.wrote.size())
		return LidRestore::Skip;
	const LidLine& l = lines[i];
	if (note.mode == "changed")
	{
		out = data.substr(0, l.at) + note.was + data.substr(l.at + l.len);
		return LidRestore::Write;
	}
	size_t end = l.at + l.len;
	bool hadNl = end < data.size();
	out = data.substr(0, l.at) + data.substr(hadNl ? end + 1 : end);
	bool wasLast = (size_t)i == lines.size() - 1;
	if (note.nl && wasLast && !out.empty() && out.back() == '\n') out.pop_back();
	if (note.mode == "created" && out.empty()) return LidRestore::Remove;
	return LidRestore::Write;
}

} // namespace

bool lidClosedNow()
{
#ifdef __linux__
	static int fd = -2;
	if (fd == -2)
	{
		fd = -1;
		DIR* d = opendir("/dev/input");
		if (d)
		{
			while (dirent* e = readdir(d))
			{
				if (strncmp(e->d_name, "event", 5) != 0) continue;
				std::string path = std::string("/dev/input/") + e->d_name;
				int f = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
				if (f < 0) continue;
				unsigned long sw[SW_MAX / (8 * sizeof(long)) + 1] = {};
				if (ioctl(f, EVIOCGBIT(EV_SW, sizeof sw), sw) >= 0 &&
				    ((sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long)))) & 1))
				{
					fd = f;
					break;
				}
				close(f);
			}
			closedir(d);
		}
	}
	if (fd < 0) return false;
	unsigned long sw[SW_MAX / (8 * sizeof(long)) + 1] = {};
	if (ioctl(fd, EVIOCGSW(sizeof sw), sw) < 0) return false;
	return ((sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long)))) & 1) != 0;
#else
	return false;
#endif
}

void lidBacklightsOn()
{
	if (lidFakeMode()) return;
	DIR* d = opendir("/sys/class/backlight");
	if (!d) return;
	while (dirent* e = readdir(d))
	{
		if (e->d_name[0] == '.') continue;
		std::string p = std::string("/sys/class/backlight/") + e->d_name + "/bl_power";
		int fd = open(p.c_str(), O_WRONLY | O_CLOEXEC);
		if (fd < 0) continue;
		if (write(fd, "0", 1) != 1) {}
		close(fd);
	}
	closedir(d);
}

void LidGuard::hold()
{
	struct stat st;
	if (stat(lidRunDir().c_str(), &st) != 0) return; // not BananaOS
	std::string etc, data;
	lidSlurp(lidEtcConf(), etc);
	bool exists = lidSlurp(lidDataConf(), data);
	if (!lidSleepEffective(etc, data))
	{
		btLog("lid: BananaOS's lid sleep is off already; nothing to change");
		return;
	}
	LidNote note;
	note.conf = lidDataConf();
	std::string out = lidSleepOff(data, exists, note);
	if (!lidWriteDurable(notePath(), lidNoteText(note), 0600))
	{
		btLog("lid: can't write %s; lid sleep left on", notePath().c_str());
		return;
	}
	if (!lidWriteDurable(note.conf, out, lidModeOf(note.conf)))
	{
		btLog("lid: can't write %s; lid sleep left on", note.conf.c_str());
		unlink(notePath().c_str());
		return;
	}
	held_ = true;
	lidPokeBananad();
	btLog("lid: sleep off while playing (was yes; %s)", note.mode == "changed" ? "line changed" : (note.mode == "added" ? "line added" : "file created"));
}

void LidGuard::restore(bool lidClosed)
{
	held_ = false;
	std::string text;
	if (!lidSlurp(notePath(), text)) return;
	LidNote note;
	if (!lidParseNote(text, note))
	{
		btLog("lid: %s unreadable; removed", notePath().c_str());
		unlink(notePath().c_str());
		return;
	}
	std::string data, out;
	bool exists = lidSlurp(note.conf, data);
	LidRestore r = lidRestoreApply(data, exists, note, out);
	bool ok = true;
	if (r == LidRestore::Write) ok = lidWriteDurable(note.conf, out, lidModeOf(note.conf));
	else if (r == LidRestore::Remove) ok = unlink(note.conf.c_str()) == 0;
	if (!ok)
	{
		btLog("lid: can't put %s back", note.conf.c_str());
		return;
	}
	unlink(notePath().c_str());
	if (r == LidRestore::Skip) btLog("lid: restore skipped; changed in BananaOS Settings");
	else btLog("lid: sleep restored");
	if (lidClosed && !lidFakeMode())
	{
		std::string etc, now;
		lidSlurp(lidEtcConf(), etc);
		lidSlurp(note.conf, now);
		if (lidSleepEffective(etc, now))
		{
			btLog("lid: closed; asking bananad to sleep");
			if (!lidAskBananadSleep()) btLog("lid: can't write %s/sleep-now", lidRunDir().c_str());
		}
	}
	lidPokeBananad();
}

void LidGuard::recover()
{
	struct stat st;
	if (noteDir_.empty() || stat(notePath().c_str(), &st) != 0) return;
	btLog("lid: a note from an unfinished run; putting BananaOS's lid sleep back");
	restore(lidClosedNow());
}

void LidGuard::tick(long long nowMs, bool wants, bool lidClosed)
{
	if (noteDir_.empty()) return;
	if (wants)
	{
		offSince_ = 0;
		if (!held_ && !tried_) hold();
		tried_ = true;
		return;
	}
	tried_ = false;
	if (!held_) return;
	// Grace so a small gap between tracks or a seek does not put lid sleep back while the lid is shut.
	if (!offSince_) offSince_ = nowMs ? nowMs : 1;
	else if (nowMs - offSince_ >= 3000)
	{
		offSince_ = 0;
		restore(lidClosed);
	}
}

void LidGuard::release(bool lidClosed)
{
	offSince_ = 0;
	tried_ = false;
	if (held_) restore(lidClosed);
}
