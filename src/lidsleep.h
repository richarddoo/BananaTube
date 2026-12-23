// BananaOS lid-sleep guard: keep the handheld awake (panels dark) while media is playing so
// closing the lid keeps the audio/video running. Adapted from Banana Player's lid guard (MIT).
// The change is made to /data/banana/bananad.conf and always undone on stop/exit; a note in the
// state folder lets the launcher or the next start undo it after a crash.
#pragma once
#include <string>

class LidGuard
{
public:
	void configure(const std::string& stateDir) { noteDir_ = stateDir; }
	// Undo a change left by a run that ended unexpectedly (crash / power loss).
	void recover();
	// wants: media is actively playing. lidClosed: current lid switch state.
	void tick(long long nowMs, bool wants, bool lidClosed);
	// Quitting (or shutting down): put BananaOS's setting back now.
	void release(bool lidClosed);
	bool holding() const { return held_; }

private:
	void hold();
	void restore(bool lidClosed);
	std::string notePath() const { return noteDir_ + "/lid-restore"; }

	std::string noteDir_;
	bool held_ = false, tried_ = false;
	long long offSince_ = 0;
};

// True when the lid switch (SW_LID) currently reports closed. Cached input fd; false off-device.
bool lidClosedNow();

// Turn both panels' backlights on (bl_power 0, brightness untouched). Used after a lid-open or wake redraw.
void lidBacklightsOn();
