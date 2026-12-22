// BananaTube Phase 3 PoC — bottom touchscreen reader (evdev), adapted from Banana Player's touch.* (MIT, tonywei92).
#pragma once
#include <functional>
#include <string>
#include <thread>

struct BtPointer
{
	enum Kind { Down, Move, Up } kind;
	float x, y;
};

class BottomTouch
{
public:
	bool start(const std::string& pathFragment, std::function<void(BtPointer)> onPointer);
	void stop();
	~BottomTouch() { stop(); }

private:
	void run();
	std::function<void(BtPointer)> onPointer;
	std::thread thread;
	int fd = -1, stopPipe[2] = {-1, -1};
	int minX = 0, maxX = 0, minY = 0, maxY = 0;
};
