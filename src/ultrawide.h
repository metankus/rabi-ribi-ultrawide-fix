#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

#define UW_VERSION "1.1.0"

struct Config {
    bool enabled = true, log = true, debug = false;
    double hudPos = 0.5;      // 0 = center, 0.5 = between, 1 = edges
    double hudAspect = 0;     // 0 = the whole view
    int fps = 120;            // 120 = a second picture between two steps of the game, 60 = as the game draws
    std::string simulate;
};
extern Config g_cfg;
extern wchar_t g_gameDir[MAX_PATH];
bool SimHas(const char* what);
const char* HudModeName();
void ConfigPoll();
void CrashFilterRearm();

// Sizes in render pixels unless the name says otherwise.
struct State {
    bool active = false;
    int w = 0, h = 0;         // the game's own picture (16:9)
    int wide = 0;             // width of the picture now
    int m = 0;                // pixels added on each side
    double scale = 1;         // render pixels per game pixel (w / 1280)
    double ml = 0;            // m in game pixels
    int hudShift = 0;         // HUD moves this far out of the 16:9 area
    int visL = 0, visR = 0;   // part of the picture that shows the room; the rest is black
    int shift = 0;            // world: picture x = the game's x + shift
    int camX = 0;             // camera value for backgrounds
};
extern State g_uw;
void HudRecalc();
int TextShiftOf(double x0, double x1);
bool CodeReady();
bool InstallMod();            // false: nothing was changed

struct ViewIn { int cam; double zoom, zoomCx, factor; double L, R; };
struct ViewOut { int shift, camX, visL, visR; };
ViewOut ComputeView(const ViewIn& in);
void RoomRange(const int16_t* types, double px, double py, int camX, int camY, double* L, double* R);
