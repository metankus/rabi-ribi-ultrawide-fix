// Rabi-Ribi 2.0.1 (own engine on DxLib, x86) - wide view.
// The game draws a 1280x720 picture (times W/1280) and its logic reads the camera everywhere, so the game's own numbers stay
// untouched. The mod
//   1. asks DxLib for a wider picture (same height, the monitor's aspect ratio),
//   2. moves the draw calls of the game (call sites in the exe) sideways: world by the wide camera, menus to the centre,
//      HUD outwards, full-screen fills over the whole width,
//   3. draws backgrounds and weather with a camera that belongs to the wide view, clipped to the original width, and
//      continues them on both sides from the recorded draw calls (tiles go on, pictures are mirrored),
//   4. widens the limits outside of which the game skips objects,
//   5. leaves everything outside the current room black, as rooms can be one 16:9 screen wide.
#include "ultrawide.h"
#include "log.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>
#include <map>
#include <string>

#ifdef UW_HOST_TEST
extern uint8_t* g_testBase;
#endif
State g_uw;
static uint8_t* g_base = nullptr;                   // the addresses below are for the preferred base 0x400000
static inline uint8_t* VA(uint32_t va) { return g_base + (va - 0x400000); }
template <class T> static inline T& G(uint32_t va) { return *(T*)VA(va); }

// ---- game data
enum : uint32_t {
    G_W = 0xc849ec, G_H = 0xc8499c, G_CAMX = 0x1470e08, G_CAMY = 0x17ea994, G_WORLD = 0x145fd32, G_CULLX = 0x145fd34,
    G_ZOOM = 0x1aded44, G_ZOOMCX = 0x1b6d028, G_FACTOR = 0xc849f8, G_ZOOMOFF = 0x1483e26, G_SNAP = 0x1ac1b40, G_ROOMTYPES = 0x123e0d0,
    G_FOCUS = 0x1b24cd8, G_FOCUSX = 0x1b24cb4, G_FOCUSY = 0x1b24cb8, G_PLAYERS = 0x1ac13d8, G_PLAYER = 0x17eeda8,
    G_SHEET = 0x1be9d0c, G_SRCX = 0x11b2540, G_SRCY = 0x11dc5ac, G_SRCW = 0x1acdc90, G_SRCH = 0x1ac005c, G_BGID = 0x1ab3090, G_SCALEX = 0x1483e18, G_SCALEY = 0x14736c4,
    // DxLib state
    D_BLEND = 0xc967a4, D_PARAM = 0xc967a8, D_BRIGHT = 0xc96800, D_MODE = 0xc96794, D_MAINW = 0xc96538, D_BITS = 0xc96548, D_HZ = 0xc9654c, D_INIT = 0xd33160,
};
static const int PLAYER_SIZE = 0x70c;

// ---- draw calls
enum Op { OP_EXTEND, OP_ROTA, OP_ROTA3, OP_GRAPH, OP_TURN, OP_LINE, OP_BOX, OP_STR, OP_STRFONT, OP_STREXT, OP_SAVE, OP_COUNT };
struct OpInfo { const char* name; uint32_t va; int args; };
static const OpInfo kOps[OP_COUNT] = {
    { "extend", 0x762610, 6 }, { "rota", 0x764ff0, 8 }, { "rota3", 0x764a30, 11 }, { "graph", 0x7630a0, 4 }, { "turn", 0x765b60, 4 }, { "line", 0x763730, 6 },
    { "box", 0x762240, 6 }, { "text", 0x7818f0, 0 }, { "textfont", 0x7819b0, 0 }, { "textext", 0x781dc0, 0 }, { "save", 0x773420, 0 },
};
static void* g_opFn[OP_COUNT];
static int(__cdecl* o_SetBlend)(int, int);
static int(__cdecl* o_SetBright)(int, int, int);
static int(__cdecl* o_SetMode)(int);
static int(__cdecl* o_SetArea)(int, int, int, int);
static int(__cdecl* o_SetScreen)(int);
static int(__cdecl* o_GetSize)(int, int*, int*);
static int(__cdecl* o_SetGraphMode)(int, int, int, int);
static int(__cdecl* o_MakeScreen)(int, int, int);
static int(__cdecl* o_CopyScreen)(int, int, int, int, int, int);
static int(__cdecl* o_FillMask)(int, int, int, int, int);

static void CallOp(int op, const int* a) {
    void* f = g_opFn[op];
    typedef int(__cdecl* F4)(int, int, int, int);
    typedef int(__cdecl* F6)(int, int, int, int, int, int);
    typedef int(__cdecl* F8)(int, int, int, int, int, int, int, int);
    typedef int(__cdecl* F11)(int, int, int, int, int, int, int, int, int, int, int);
    switch (kOps[op].args) {
    case 4: ((F4)f)(a[0], a[1], a[2], a[3]); break;
    case 6: ((F6)f)(a[0], a[1], a[2], a[3], a[4], a[5]); break;
    case 8: ((F8)f)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]); break;
    case 11: ((F11)f)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); break;
    }
}

static int g_areaL = -1, g_areaR = -1;
static void Area(int l, int r) {
    if (r < l) r = l;
    if (l == g_areaL && r == g_areaR) return;
    g_areaL = l; g_areaR = r;
    o_SetArea(l, 0, r, g_uw.h);
}

struct PenState { int blend, param, mode; uint32_t bright; };
static PenState GetState() { return { G<int>(D_BLEND), G<int>(D_PARAM), G<int>(D_MODE), G<uint32_t>(D_BRIGHT) & 0xffffff }; }
static void SetState(const PenState& s) {      // DxLib itself skips values that do not change
    o_SetBlend(s.blend, s.param);
    o_SetMode(s.mode);
    o_SetBright((s.bright >> 16) & 255, (s.bright >> 8) & 255, s.bright & 255);
}

static void BlackSides(int l, int r, int blend, int param) {    // black left of l and right of r
    PenState s = GetState();
    o_SetBlend(blend, param);
    o_SetBright(255, 255, 255);
    Area(0, g_uw.wide);
    if (l > 0) { int a[6] = { 0, 0, l, g_uw.h, 0, 1 }; CallOp(OP_BOX, a); }
    if (r < g_uw.wide) { int a[6] = { r, 0, g_uw.wide, g_uw.h, 0, 1 }; CallOp(OP_BOX, a); }
    SetState(s);
}

// ---- geometry of one draw call, in the game's own picture coordinates
static inline float AsF(int v) { float f; memcpy(&f, &v, 4); return f; }
static inline int AsI(float f) { int v; memcpy(&v, &f, 4); return v; }
struct Box { double x0, x1, y0, y1; };
static Box BoxOf(int op, const int* a) {
    int w = 0, h = 0;
    switch (op) {
    case OP_EXTEND: case OP_LINE: case OP_BOX:
        return { (double)std::min(a[0], a[2]), (double)std::max(a[0], a[2]), (double)std::min(a[1], a[3]), (double)std::max(a[1], a[3]) };
    case OP_GRAPH: case OP_TURN:
        o_GetSize(a[2], &w, &h);
        return { (double)a[0], (double)a[0] + w, (double)a[1], (double)a[1] + h };
    case OP_ROTA: case OP_ROTA3: {
        o_GetSize(a[op == OP_ROTA ? 4 : 7], &w, &h);
        double ex = fabs(AsF(a[op == OP_ROTA ? 2 : 4])), ey = fabs(AsF(a[op == OP_ROTA ? 2 : 5]));
        double hw = w * ex / 2, hh = h * ey / 2;    // the game always turns pictures around their middle
        if (AsF(a[op == OP_ROTA ? 3 : 6]) != 0) hw = hh = sqrt(hw * hw + hh * hh);
        return { a[0] - hw, a[0] + hw, a[1] - hh, a[1] + hh };
    }
    }
    return { (double)a[0], (double)a[0], (double)a[1], (double)a[1] };
}
static void ShiftX(int op, int* a, int dx) {
    a[0] += dx;
    if (op == OP_EXTEND || op == OP_LINE || op == OP_BOX || op == OP_SAVE) a[2] += dx;
}
static void MirrorX(int* op, int* a, int edge2) {               // about x = edge2 / 2
    switch (*op) {
    case OP_EXTEND: case OP_LINE: case OP_BOX: a[0] = edge2 - a[0]; a[2] = edge2 - a[2]; break;
    case OP_GRAPH: case OP_TURN: { int w = 0, h = 0; o_GetSize(a[2], &w, &h); a[0] = edge2 - a[0] - w; *op = *op == OP_GRAPH ? OP_TURN : OP_GRAPH; break; }
    case OP_ROTA: a[0] = edge2 - a[0]; a[6] = !a[6]; a[3] = AsI(-AsF(a[3])); break;
    case OP_ROTA3: a[0] = edge2 - a[0]; a[9] = !a[9]; a[6] = AsI(-AsF(a[6])); break;
    }
}
// Fills are a few pixels of a sheet, stretched: the last pixel of the picture shows the (white) neighbour in the sheet. They end outside.
static const int OVER = 8;
static void Fill(int* a, int l, int r) {                        // extend from l to r, keeping a flip
    if (l <= 0) l = -OVER;
    if (r >= g_uw.wide) r = g_uw.wide + OVER;
    if (a[0] <= a[2]) { a[0] = l; a[2] = r; } else { a[0] = r; a[2] = l; }
}
static void FullWidth(int* a) { Fill(a, 0, g_uw.wide); }

// ---- backgrounds: recorded draw calls, continued on the sides
enum { SHEET_SOLID = 238, SHEET_EDGES = 262, SHEET_LOWHP = 107, SHEET_FRAME = 188, SHEET_PAPER = 185, SHEET_ROOM = 114, SHEET_MENU = 115 };
struct Rec { int op; int a[11]; PenState s; int sheet, srcw; Box b; uint32_t key, look; float period; int nLeft, nRight, fromLeft, fromRight; bool full; uint32_t src, same; int waveA, waveB; bool shortEnd; float trueW; };
static std::vector<Rec> g_rec;
static std::vector<int> g_order;
static bool g_recOn = false, g_weather = false, g_recFull = false;
static struct { uint32_t look; float period; } g_periods[512];  // distance of repeated pictures seen before
static std::vector<int> g_keep;                                 // cut-out pictures the game freed while its background was recorded
static void* g_freeFn = nullptr;
static uint8_t g_particles[65536 / 8];
static int g_sheetCount[1024];
static bool Small(const Rec& r) { return r.b.x1 - r.b.x0 <= g_uw.w / 8; }     // a particle; houses and trees are bigger and drawn 5 times (outline)

static uint32_t Mix(uint32_t h, uint32_t v) { h ^= v + 0x9e3779b9 + (h << 6) + (h >> 2); return h; }
static void Record(int op, const int* a, int sheet) {
    if (g_rec.size() >= 8000) {
        if (!g_recFull) LogLine("background %d: too many draw calls, the sides miss some", G<int>(G_BGID));
        g_recFull = true;
        return;
    }
    Rec r = {};
    r.op = op; r.fromLeft = r.fromRight = 1; r.waveA = -1;
    memcpy(r.a, a, kOps[op].args * 4);
    r.s = GetState();
    r.sheet = sheet;
    r.srcw = sheet >= 0 ? G<int16_t>(G_SRCW) : 9999;
    r.b = BoxOf(op, a);
    r.trueW = sheet >= 0 && op == OP_EXTEND && a[2] > a[0] && r.srcw > 16 ? G<float>(G_SCALEX) : 0;
    uint32_t h = Mix(op, sheet);
    if (sheet >= 0) { h = Mix(h, G<int16_t>(G_SRCX)); h = Mix(h, G<int16_t>(G_SRCY)); h = Mix(h, G<int16_t>(G_SRCW)); h = Mix(h, G<int16_t>(G_SRCH)); }
    r.src = h;
    // the scale, not the width in pixels: that one changes by 1 from copy to copy, as the ends are rounded
    if (sheet >= 0) { h = Mix(h, (int)floor(G<float>(G_SCALEX) * 1000 + 0.5)); h = Mix(h, (int)floor(G<float>(G_SCALEY) * 1000 + 0.5)); }
    else h = Mix(h, (int)(r.b.x1 - r.b.x0 + 2) / 4);
    r.look = Mix(h, G<int>(G_BGID)) | 1;
    h = Mix(h, (int)r.b.y0); h = Mix(h, (int)r.b.y1); r.same = Mix(h, r.s.blend); r.key = Mix(r.same, r.s.param);
    g_rec.push_back(r);
}

// The game rounds both ends of a tile up on their own. A tile of 2415 game pixels is 3622.5 wide at 1080p: while the camera zooms, one pixel
// between two of them often stays empty, or two translucent ones overlap by one (a dark or light line from top to bottom). The game covers
// that itself only for opaque tiles. A gap of more than one game pixel is part of the art and stays.
// near_: distance on the screen between the end of one tile and the start of the next; exact: the same before rounding. Returns how far the start moves.
static int SeamFix(int near_, double exact, double zoom, bool translucent) {
    if (fabs(exact) >= 0.99 * zoom) return 0;
    return near_ > 0 || translucent ? -near_ : 0;
}
static double WorldZoom() {                                     // as in the game's 0x408aa0
    double z = G<uint8_t>(G_ZOOMOFF) ? 1 : G<float>(G_ZOOM), f = G<float>(G_FACTOR);
    if (!(z > 0.05 && z < 20)) z = 1;
    return f > 1 && f < 20 ? z / f : z;
}
struct Tile { uint32_t src; int blend, param, a[4]; double x, y, w, h; };
static Tile g_tiles[32];                                        // the last pieces of this background; a column or row of it has up to 17
static int g_tileN = 0;
static void CloseSeams(int* a) {                                // a = the game's own picture coordinates of a sprite (0x407810, mode 1)
    Tile t = { 0, G<int>(D_BLEND), G<int>(D_PARAM), { a[0], a[1], a[2], a[3] }, G<float>(0x1473638), G<float>(0x1ac0054), G<float>(G_SCALEX), G<float>(G_SCALEY) };
    if (G<int16_t>(G_SRCW) <= 16 || G<int16_t>(G_SRCH) <= 16 || !(t.w > 0) || !(t.h > 0)) return;
    t.src = Mix(Mix(Mix(Mix(G<int16_t>(G_SHEET), G<int16_t>(G_SRCX)), G<int16_t>(G_SRCY)), G<int16_t>(G_SRCW)), G<int16_t>(G_SRCH));
    const double zoom = WorldZoom();
    const bool translucent = t.param < 250;                     // from 250 on the game makes them overlap on purpose
    int dx = 0, dy = 0;
    for (int i = std::max(0, g_tileN - 32); i < g_tileN && !(dx && dy); i++) {
        const Tile& o = g_tiles[i % 32];
        if (o.src != t.src || o.blend != t.blend || o.param != t.param || fabs(o.w - t.w) > 0.01 || fabs(o.h - t.h) > 0.01) continue;
        if (!dx && o.a[1] == t.a[1] && o.a[3] == t.a[3]) dx = SeamFix(t.a[0] - o.a[2], t.x - o.x - o.w, zoom, translucent);
        if (!dy && o.a[0] == t.a[0] && o.a[2] == t.a[2]) dy = SeamFix(t.a[1] - o.a[3], t.y - o.y - o.h, zoom, translucent);
    }
    g_tiles[g_tileN++ % 32] = t;
    a[0] += dx; a[1] += dy;
}

// The game cuts one temporary picture out of a sheet per draw call and frees it before the next one; the recorded calls still need them.
static void FreeKept() {
    for (int h : g_keep) ((int(__cdecl*)(int, int))g_freeFn)(h, 0);
    g_keep.clear();
}

// A wave (lava): narrow strips side by side, each at its own height. The sides go on with the curve, not with rows of strips.
static void FindWaves() {
    int n = (int)g_rec.size();
    for (int i = 0; i < n;) {
        int j = i + 1;
        bool level = true;
        const Rec& f = g_rec[i];
        const double lap = std::max(1.5, (f.b.x1 - f.b.x0) / 8); // the strips of the town's water overlap by 2 of 32 pixels
        if (f.op == OP_EXTEND && f.b.x0 <= 2 && Small(f))
            for (; j < n; j++) {
                const Rec &p = g_rec[j - 1], &q = g_rec[j];
                if (q.op != OP_EXTEND || q.src != f.src || q.s.blend != f.s.blend || q.s.param != f.s.param || fabs(q.b.x0 - p.b.x1) > lap || fabs(q.b.y0 - p.b.y0) > (f.b.x1 - f.b.x0) * 2) break;
                level &= fabs(q.b.y0 - f.b.y0) <= 1;
            }
        if (j - i >= 8 && !level && g_rec[j - 1].b.x1 >= g_uw.w - 2) for (int k = i; k < j; k++) { g_rec[k].waveA = i; g_rec[k].waveB = j - 1; }
        i = j;
    }
}

// A row of thin strips from edge to edge: one row even if every strip has its own transparency (the floor of background 126 is lighter
// near the player), and even if the game stops it a little before the right edge. g_order[s0..s1) = the same picture at any transparency.
static void ThinRow(int s0, int s1) {
    const double W = g_uw.w, M = g_uw.m, x0 = g_rec[g_order[s0]].b.x0, width = g_rec[g_order[s0]].b.x1 - x0;
    if (s1 - s0 < 24 || g_rec[g_order[s0]].op != OP_EXTEND || width < 4 || width > 20 * g_uw.scale) return;
    static std::vector<int> row;
    row.assign(g_order.begin() + s0, g_order.begin() + s1);
    std::sort(row.begin(), row.end(), [](int p, int q) { return g_rec[p].b.x0 != g_rec[q].b.x0 ? g_rec[p].b.x0 < g_rec[q].b.x0 : p < q; });
    const double left = g_rec[row.front()].b.x0, right = g_rec[row.back()].b.x0;
    int places = 1;
    for (size_t k = 1; k < row.size(); k++) {
        double d = g_rec[row[k]].b.x0 - g_rec[row[k - 1]].b.x0;
        if (g_rec[row[k]].waveA >= 0 || d > 1.5 && fabs(d - width) > 2.5) return;
        places += d > 1.5;
    }
    if (places < 24) return;
    const double p = (right - left) / (places - 1);
    if (left > 2 || right + p < W - 40 * g_uw.scale) return;
    for (int i : row) {
        Rec& r = g_rec[i];
        r.period = (float)p; r.nLeft = r.nRight = 0; r.fromLeft = r.fromRight = 1;
        if (r.b.x0 <= left + 1.5) while (r.nLeft < 200 && r.b.x1 - (r.nLeft + 1) * p > -M) r.nLeft++;
        if (r.b.x0 >= right - 1.5) { while (r.nRight < 200 && r.b.x0 + (r.nRight + 1) * p < W + M) r.nRight++; r.shortEnd = right + p < W - 1; }
    }
}

// Finds rows of the same picture at a constant distance and how many more of them each side needs.
static LONGLONG g_cost = 0, g_costMax = 0, g_costFrame = 0;
static LONGLONG Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static int g_draws = 0, g_costDraws = 0, g_costRecs = 0, g_side = 0, g_costSide = 0;        // for the [cost] line
static void FindTiles() {
    const double W = g_uw.w, M = g_uw.m, tol = 40 * g_uw.scale;
    int n = (int)g_rec.size();
    g_costRecs = std::max(g_costRecs, n);
    g_order.resize(n);
    for (int i = 0; i < n; i++) {
        g_order[i] = i;
        Rec& r = g_rec[i];
        r.full = r.b.x0 <= tol && r.b.x1 >= W - tol;
    }
    std::sort(g_order.begin(), g_order.end(), [](int p, int q) {
        const Rec &a = g_rec[p], &b = g_rec[q];
        return a.same != b.same ? a.same < b.same : a.key != b.key ? a.key < b.key : a.b.x0 != b.b.x0 ? a.b.x0 < b.b.x0 : p < q;
    });
    memset(g_sheetCount, 0, sizeof g_sheetCount);
    FindWaves();
    int s0 = 0, s1 = 0;                                         // the same picture at any transparency: g_order[s0..s1)
    for (int i = 0; i < n;) {
        if (i >= s1) { s0 = i; for (s1 = i + 1; s1 < n && g_rec[g_order[s1]].same == g_rec[g_order[i]].same;) s1++; }
        // The game may draw one copy with another transparency than the rest (the outline of the first flags after a dialog): no copy goes on top of it.
        auto taken = [&](double x) {
            for (int k = s0; k < s1; k++) if (fabs(g_rec[g_order[k]].b.x0 - x) <= 4) return true;
            return false;
        };
        int j = i + 1;
        while (j < n && g_rec[g_order[j]].key == g_rec[g_order[i]].key) j++;
        Rec &first = g_rec[g_order[i]], &last = g_rec[g_order[j - 1]];
        double width = first.b.x1 - first.b.x0, p = 0;
        auto& seen = g_periods[first.look % 512];
        if (j - i >= 2) {
            p = (last.b.x0 - first.b.x0) / (j - i - 1);
            bool ok = p >= 8 && width <= 4 * p;              // copies lying on top of each other = a soft light, not a row
            for (int k = i + 1; ok && k < j; k++) ok = fabs(g_rec[g_order[k]].b.x0 - g_rec[g_order[k - 1]].b.x0 - p) <= 2.5;
            if (ok && j - i == 2) ok = fabs(p - width) <= 4 || (seen.look == first.look && fabs(seen.period - p) <= 2.5);
            if (!ok) p = 0;
            else if (j - i > 2 || seen.look != first.look) { seen.look = first.look; seen.period = (float)p; }
        } else if (seen.look == first.look) p = seen.period;
        if (first.waveA >= 0) {}
        else if (p >= 8 && first.srcw > 16 * (first.sheet == SHEET_SOLID)) {
            for (int k = i; k < j; k++) g_rec[g_order[k]].period = (float)p;
            if (first.b.x0 - p <= 2) while (first.nLeft < 200 && first.b.x1 - (first.nLeft + 1) * p > -M) first.nLeft++;
            if (last.b.x0 + p >= W - 2) while (last.nRight < 200 && last.b.x0 + (last.nRight + 1) * p < W + M) last.nRight++;
            first.fromLeft = last.fromRight = 1;
            while (first.fromLeft <= first.nLeft && taken(first.b.x0 - first.fromLeft * p)) first.fromLeft++;
            while (last.fromRight <= last.nRight && taken(last.b.x0 + last.fromRight * p)) last.fromRight++;
        } else
            for (int k = i; k < j; k++) { const Rec& r = g_rec[g_order[k]]; if (r.waveA < 0 && !r.full && Small(r) && r.sheet >= 0 && r.sheet < 1024) g_sheetCount[r.sheet]++; }
        if (j >= s1) ThinRow(s0, s1);
        i = j;
    }
}

// [Debug] a copy placed where the game has drawn the same picture itself (dark flags in the town, 2026-12-23)
static int g_ghostSeen = 0, g_ghosts = 0, g_pan = 0;
static void FindGhosts() {
    static uint32_t seen[64]; int& nSeen = g_ghostSeen;
    for (const Rec& e : g_rec) for (int k = -e.nLeft; k <= e.nRight; k++) {
        if (!k || (k < 0 && -k < e.fromLeft) || (k > 0 && k < e.fromRight)) continue;
        double x = e.b.x0 + k * e.period;
        if (x + e.b.x1 - e.b.x0 < -g_uw.m || x > g_uw.w + g_uw.m) continue;
        for (const Rec& o : g_rec) {
            if (o.src != e.src || o.s.blend != e.s.blend || fabs(o.b.x0 - x) > 7 || fabs(o.b.y0 - e.b.y0) > 1 || fabs(o.b.y1 - e.b.y1) > 1) continue;
            g_ghosts++;
            uint32_t id = Mix(e.src, G<int>(G_BGID)); bool known = nSeen >= 64;
            for (int i = 0; i < nSeen; i++) known |= seen[i] == id;
            if (!known) { seen[nSeen++] = id; LogLine("[ANOM] ghost: bg %d sheet %d width %.0f/%.0f blend %d/%d at %.0f, period %.1f, cam %d zoom %g n %d..%d", G<int>(G_BGID), e.sheet, e.b.x1 - e.b.x0, o.b.x1 - o.b.x0, e.s.blend, e.s.param, x, e.period, G<int>(G_CAMX), G<float>(G_ZOOM), e.nLeft, e.nRight); }
            break;
        }
    }
}

static bool g_dump = false, g_dumpNow = false;
static uint32_t g_iqKey;                                        // interp.inl: which background piece a copy on the sides belongs to
static void DrawSide(int l, int r) {
    if (r <= l) return;
    Area(l, r);
    const int W = g_uw.w, M = g_uw.m;
    auto put = [&](int op, const int* src, int dx) {
        int a[11];
        memcpy(a, src, sizeof a);
        ShiftX(op, a, dx + M);
        if (g_dumpNow) LogLine("[side] %d..%d op %d x %d..%d y %d..%d blend %d/%d", l, r, op, a[0], a[2], a[1], a[3], G<int>(D_BLEND), G<int>(D_PARAM));
        CallOp(op, a);
        g_side++;
    };
    auto visible = [&](const Box& b, double dx) { return b.x1 + dx + M > l && b.x0 + dx + M < r; };
    for (const Rec& e : g_rec) {
        SetState(e.s);
        g_iqKey = Mix(e.look, l < M) | 1;
        if (e.full && e.op == OP_EXTEND && e.srcw <= 64) {      // plain colour or a gradient from top to bottom
            int a[11];
            memcpy(a, e.a, sizeof a);
            FullWidth(a);
            CallOp(e.op, a);
            continue;
        }
        if (visible(e.b, 0)) put(e.op, e.a, 0);
        if (e.period > 0) {
            const bool tight = e.trueW > 0 && fabs(e.period - e.trueW) <= 1.01;     // the tiles touch: so do the copies (SeamFix)
            auto step = [&](int k) { return (int)floor(k * e.period + 0.5); };
            const int apart = (int)(e.b.x0 - e.b.x1);
            auto seam = [&](int k) { return tight ? SeamFix(step(k) - step(k - 1) + apart, 0, 1, e.s.param < 250) : 0; };      // the k-th copy and the one before it
            for (int k = e.fromLeft; k <= e.nLeft; k++) {
                int dx = -step(k), c[11];
                if (!visible(e.b, dx)) continue;
                memcpy(c, e.a, sizeof c);
                c[2] -= seam(k) * (e.op == OP_EXTEND);          // here the copy lies left of its neighbour: its right end moves
                put(e.op, c, dx);
            }
            bool gap = e.shortEnd && l >= M + W;                // the row stops inside the game's own picture: go on from there
            if (gap) Area(M + (int)ceil(e.b.x1), r);
            for (int k = e.fromRight; k <= e.nRight; k++) {
                int dx = step(k), c[11];
                if (!gap && !visible(e.b, dx)) continue;
                memcpy(c, e.a, sizeof c);
                c[0] += seam(k) * (e.op == OP_EXTEND);
                put(e.op, c, dx);
            }
            if (gap) Area(l, r);
        } else if (e.waveA >= 0) {                              // turned by 180 degrees around the end of the wave: height and slope go on
            const Rec& end = g_rec[l < M ? e.waveA : e.waveB];
            int a[11], dy = 2 * (end.a[1] - e.a[1]), dx = (int)floor(l < M ? 2 * end.b.x0 - e.b.x0 - e.b.x1 : 2 * end.b.x1 - e.b.x0 - e.b.x1);
            memcpy(a, e.a, sizeof a);
            a[1] += dy; a[3] += dy;
            if (visible(e.b, dx)) put(e.op, a, dx);
        } else if (e.full) {
            if (e.sheet == SHEET_ROOM) continue;                // a small room in the middle of a black picture
            if (e.sheet == SHEET_SOLID && (e.b.x0 < -40 * g_uw.scale || e.b.x1 > W + 40 * g_uw.scale)) continue;   // rectangles inside each other: their real edges are drawn above
            int op = e.op, a[11];
            memcpy(a, e.a, sizeof a);
            double edge = l < M ? e.b.x0 : e.b.x1;
            bool open = l < M ? edge + M > l : edge + M < r;    // the picture itself ends inside this side
            if (open) { MirrorX(&op, a, (int)floor(2 * edge + 0.5)); put(op, a, 0); }
        } else if (kOps[e.op].args) {
            bool wrap = g_weather;
            if (e.sheet >= 0 && e.sheet < 1024 && Small(e)) {
                if (g_sheetCount[e.sheet] >= 5) g_particles[e.sheet / 8] |= 1 << (e.sheet % 8);
                wrap |= (g_particles[e.sheet / 8] >> (e.sheet % 8)) & 1;
            }
            if (wrap) { if (visible(e.b, -W)) put(e.op, e.a, -W); if (visible(e.b, W)) put(e.op, e.a, W); }
        }
    }
    g_iqKey = 0;
}

// ---- phases of a frame
enum Phase { PH_UI, PH_HUD, PH_WORLD, PH_BG };
static Phase g_force = PH_UI;
static bool g_forced = false, g_worldFrame = false, g_prevWorld = false, g_manualBg = false, g_camSwapped = false, g_cullWide = false;
static int g_bgDepth = 0, g_camSaved = 0;
static float g_textLimit = 1279.0f, g_colLimit = 1280.0f, g_objMin = 0.0f, g_objMax = 1280.0f;
static float g_tileRadius = 853.33331f;                        // tiles further from the middle of the 16:9 picture are not drawn
static int g_bigL = 13, g_bigR = 14;                            // columns searched for big decorations outside the picture
static int g_cols = 1, g_glowMin = -16, g_glowMax = 1296, g_labelMin = -32, g_labelMax = 1312;
static int g_edge = 0, g_lineMin = -96, g_lineMax = 1376, g_beamMin = -1, g_beamMax = 1281, g_line45 = 45, g_line70 = 70;
static void* g_pointFn; static uint8_t* g_curved; static int* g_camX;
static int g_spawnNear = 640; static float g_crowdFar = 832.0f;  // town crowd: created when its place is nearer to the middle than this, removed when farther
static double g_wakeLo = 0, g_wakeHi = 0; static int g_wakeCam = 1 << 30; static void* g_onScreen;     // part of the room in the last picture, in 16:9 game pixels (0..1280 = the game's own view)
static int g_waveIdx = -2, g_waveX = -48, g_waveEnd = 1440;    // lava wave of a boss: columns of 24 pixels, first number, first and last x
static int g_hide = -2;                                         // [Debug] sheet that is not drawn

static void Cull(bool wide) {
    g_cullWide = wide;
    int v = (int)(8 * g_uw.scale);
    if (wide) v = -(int)(2 * g_uw.m + 64 * g_uw.scale);
    G<int16_t>(G_CULLX) = (int16_t)std::max(v, -32000);
    g_textLimit = wide ? (float)(1279 + 2 * g_uw.ml) : 1279.0f;
}

static Phase CurPhase() {
    if (g_bgDepth) return PH_BG;
    if (g_forced && g_force == PH_WORLD) return PH_WORLD;
    if (G<uint8_t>(G_WORLD) && g_worldFrame) return PH_WORLD;
    return g_forced ? g_force : PH_UI;
}

static void BeginBg(bool weather) {
    if (g_bgDepth++) return;
    g_weather = weather;
    g_tileN = 0;
    g_rec.clear();
    g_recFull = false;
    static int lastBg = -1;
    if (G<int>(G_BGID) != lastBg) { lastBg = G<int>(G_BGID); memset(g_particles, 0, sizeof g_particles); }
    g_recOn = g_worldFrame && (g_uw.visL < g_uw.m || g_uw.visR > g_uw.m + g_uw.w);
    g_camSwapped = g_worldFrame;
    if (!g_camSwapped) return;
    g_camSaved = G<int>(G_CAMX);
    G<int>(G_CAMX) = g_uw.camX;
}
static void CameraBack() {
    if (g_camSwapped && G<int>(G_CAMX) == g_uw.camX) G<int>(G_CAMX) = g_camSaved;
    g_camSwapped = false;
}
static int __cdecl KeepPicture(int handle) {     // 1 = freed later, by FreeKept
    if (!g_uw.active || !g_bgDepth || !g_recOn || g_keep.size() >= 8000) return 0;
    g_keep.push_back(handle);
    return 1;
}
static void ReplaySides() {                      // draws what was recorded so far on the sides
    if (!g_recOn || g_rec.empty()) return;
    PenState s = GetState();
    FindTiles();
    if (g_cfg.debug) { LONGLONG t = Now(); FindGhosts(); g_costFrame -= Now() - t; }       // a check for tests: not part of the mod's cost
    DrawSide(g_uw.visL, std::min(g_uw.m, g_uw.visR));
    DrawSide(std::max(g_uw.m + g_uw.w, g_uw.visL), g_uw.visR);
    SetState(s);
    g_rec.clear();
}
static void EndBg() {
    if (!g_bgDepth || --g_bgDepth) return;
    CameraBack();
    ReplaySides();
    FreeKept();
}

// Pictures the game cuts into lines of one pixel to let them wave (backgrounds 124, 130..133: up to 360 lines, each drawn twice with another
// blend mode). Recorded, they cost up to 5 ms a frame: every blend change is a new batch for the graphics card. A line is longer than the
// 16:9 picture, so it is just not cut off there; a missing end is mirrored at once, in the same blend mode.
static bool ThinLine(int op, int* a, int sheet) {
    if (!g_recOn || op != OP_EXTEND || sheet < 0 || sheet == SHEET_SOLID || G<int16_t>(G_SRCH) > 2 || G<int16_t>(G_SRCW) <= 64) return false;
    Box b = BoxOf(op, a);
    const double tol = 40 * g_uw.scale, M = g_uw.m;
    if (b.x0 > tol || b.x1 < g_uw.w - tol || b.y1 - b.y0 > 4 * g_uw.scale) return false;
    ReplaySides();                                              // what lies under the lines
    Area(g_uw.visL, g_uw.visR);
    for (double e : { b.x0, b.x1 }) {
        if (e == b.x0 ? e + M <= g_uw.visL : e + M >= g_uw.visR) continue;
        int o = op, c[11];
        memcpy(c, a, kOps[op].args * 4);
        MirrorX(&o, c, (int)floor(2 * e + 0.5));
        ShiftX(o, c, g_uw.m);
        CallOp(o, c);
        g_side++;
    }
    ShiftX(op, a, g_uw.m);
    return true;
}

// ---- wide camera
ViewOut ComputeView(const ViewIn& in) {
    const double m = g_uw.ml;
    double z = in.zoom, f = in.factor;
    if (!(z > 0.05 && z < 20)) z = 1;
    if (!(f > 0.05 && f < 20)) f = 1;
    double k = z / f, C = -(double)in.cam, vl = C + in.zoomCx * f, vr = vl + 1280 / k;
    double L = std::min(in.L, vl), R = std::max(in.R, vr), vw = (1280 + 2 * m) / k, D = vl - m / k;
    if (R - L >= vw) D = std::min(std::max(D, L), R - vw);
    else D = (L + R - vw) / 2;
    double Dc = D - in.zoomCx * f + m / k;
    if (z == 1 && f == 1) Dc = floor(Dc + 0.5);
    D = Dc + in.zoomCx * f - m / k;
    ViewOut o;
    o.camX = -(int)floor(Dc + 0.5);
    o.shift = g_uw.m + (int)floor((C - Dc) * k * g_uw.scale + 0.5);
    auto px = [&](double x) { double v = floor((x - D) * k * g_uw.scale + 0.5); return (int)std::min(std::max(v, 0.0), (double)g_uw.wide); };
    o.visL = px(L);
    o.visR = px(R);
    if (o.visL <= 1) o.visL = 0;
    if (o.visR >= g_uw.wide - 1) o.visR = g_uw.wide;
    return o;
}

// The part of the map row the camera can show without leaving the room (rules of the game's camera, 0x604ea0).
void RoomRange(const int16_t* types, double px, double py, int camX, int camY, double* L, double* R) {
    int col = std::min(std::max((int)(px / 1280), 0), 24), row = std::min(std::max((int)(py / 720), 0), 17);
    auto type = [&](int c, int r) { int t = types[c * 18 + r]; return t == 5 ? 2 : t; };
    int t = type(col, row), a = col, b = col;
    if (t == 2 || t == -1 || t == 4) {
        while (a > 0 && type(a - 1, row) == t) a--;
        while (b < 24 && type(b + 1, row) == t) b++;
    }
    if (t == 4) {       // two rows can be on the screen: only what belongs to the room in both
        int top = std::min(std::max(-camY, 0) / 720, 17), bottom = std::min((std::max(-camY, 0) + 719) / 720, 17);
        for (int r : { top, bottom }) {
            if (r == row || type(col, r) != 4) continue;
            int a2 = col, b2 = col;
            while (a2 > a && type(a2 - 1, r) == 4) a2--;
            while (b2 < b && type(b2 + 1, r) == 4) b2++;
            a = std::max(a, a2); b = std::min(b, b2);
        }
    }
    *L = a * 1280.0;
    *R = (b + 1) * 1280.0;
    (void)camX;
}

static double g_roomLo = 0, g_roomHi = 0;
static void WorldBegin() {
    static double L = 0, R = 0, lastL = 0, lastR = 0, lastX = 0, lastY = 0;
    static int lastCam = 1 << 30, lastCamY = 0;
    int cam = G<int>(G_CAMX);
    double tl = -cam, tr = tl + 1280;
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    int idx = G<int>(G_PLAYER);
    bool focus = G<int>(G_FOCUS) > 0;
    if (focus || pl) {
        if (idx < 0 || idx > 102) idx = 0;
        double x = focus ? G<float>(G_FOCUSX) : *(float*)(pl + idx * PLAYER_SIZE + 0x14), y = focus ? G<float>(G_FOCUSY) : *(float*)(pl + idx * PLAYER_SIZE + 0x18);
        // Nothing moved: the room stays. The map page of the pause menu loads the rooms of the area it shows into the same table.
        if (g_prevWorld && cam == lastCam && G<int>(G_CAMY) == lastCamY && x == lastX && y == lastY) { tl = lastL; tr = lastR; }
        else if (x > -1e6 && x < 1e6 && y > -1e6 && y < 1e6) RoomRange(&G<int16_t>(G_ROOMTYPES), x, y, cam, G<int>(G_CAMY), &tl, &tr);
        lastX = x; lastY = y;
    }
    lastL = tl; lastR = tr; lastCamY = G<int>(G_CAMY);
    if (!g_prevWorld || G<int>(G_SNAP) > 0 || abs(cam - lastCam) > 400) { L = tl; R = tr; }
    else {              // rooms without a cut between them: as smooth as the game's camera
        L = fabs(tl - L) < 2 ? tl : L + (tl - L) / 8;
        R = fabs(tr - R) < 2 ? tr : R + (tr - R) / 8;
    }
    lastCam = cam;
    ViewIn in = { cam, 1, 0, G<float>(G_FACTOR), L, R };
    if (!G<uint8_t>(G_ZOOMOFF)) { in.zoom = G<float>(G_ZOOM); in.zoomCx = in.zoom != 1 ? G<float>(G_ZOOMCX) : 0; }
    ViewOut v = ComputeView(in);
    g_uw.shift = v.shift; g_uw.camX = v.camX; g_uw.visL = v.visL; g_uw.visR = v.visR;
    double k = (in.zoom > 0.05 && in.zoom < 20 ? in.zoom : 1) / (in.factor > 0.05 && in.factor < 20 ? in.factor : 1);     // screen pixels -> places in the room (objects know no zoom)
    double left = cam - v.camX + in.zoomCx * in.factor - g_uw.ml / k;
    g_wakeLo = left + v.visL / g_uw.scale / k; g_wakeHi = left + v.visR / g_uw.scale / k; g_wakeCam = cam;
    g_roomLo = L + cam; g_roomHi = R + cam;
    int more = std::max(0, (int)ceil((v.shift - v.visL) / g_uw.scale / 24));
    g_waveIdx = -2 - more; g_waveX = -48 - 24 * more; g_waveEnd = std::max(1440, (int)((v.visR - v.shift) / g_uw.scale) + 48);
    BlackSides(g_uw.visL, g_uw.visR, 0, 255);
    Cull(true);
}

// [Debug] Debug=1: ultrawide_cmd.txt in the game folder (one command: dump, hide <sheet>, hud center|between|edges), deleted when done; cost every 10 s
static int g_costFrames = 0;
struct Timed { LONGLONG t; Timed() : t(g_cfg.debug ? Now() : 0) {} ~Timed() { if (t) g_costFrame += Now() - t; } };
// Test commands. The map of the area is in memory: event numbers per 64x64 tile (500x200), background id per 1280x720 cell.
struct Hold { uint32_t va; char type; double v; };
static float g_panY = 0;
static std::vector<Hold> g_holds;                               // hold: written every frame; va < 100000 = offset in the player and object records
static void Poke(const Hold& x) {
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    if (x.va < 0x100000 && !pl) return;
    uint8_t* p = x.va < 0x100000 ? pl + G<int>(G_PLAYER) * PLAYER_SIZE + x.va : VA(x.va);
    if (x.type == 'f') *(float*)p = (float)x.v; else if (x.type == 's') *(int16_t*)p = (int16_t)x.v; else if (x.type == 'b') *p = (uint8_t)x.v; else *(int*)p = (int)x.v;
}
// "births": logs every object at the moment it starts or stops to exist, and its distance from the middle of the wide picture (it shows 860 to each side)
static bool g_births = false;
// "hidden 1" ... "hidden 0": per object id, in how many frames the game drew it inside the 16:9 part and on the sides (existing but not drawn on the sides = pop-in)
static bool g_hidden = false;
static bool g_seen[102];
struct Vis { int in, inDrawn, out, outDrawn; std::string miss; };
static std::map<int, Vis> g_vis;
static uint32_t DrawnBy(const int* a) {                        // the game code that called the sprite function of this draw call (0 = not found)
    for (int i = 0; i < 400; i++) {
        uint32_t v = (uint32_t)a[i] - (uint32_t)g_base + 0x400000;
        if (v < 0x40d000 || v >= 0x760000) continue;
        uint8_t* p = VA(v) - 5;
        uint32_t t = p[0] == 0xe8 ? (uint32_t)(p + 5 + *(int*)(p + 1) - g_base) + 0x400000 : 0;
        if (t >= 0x407000 && t < 0x40d000) return v;
    }
    return 0;
}
static bool FromTiles(uint32_t v) { return v >= 0x5fc000 && v < 0x604000 || v >= 0x446050 && v < 0x4470f0; }   // big decorations; ground tiles
static void HiddenDraw(const Box& b) {                          // before the shift: 16:9 screen pixels
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    if (!pl || b.x1 - b.x0 > 500 * g_uw.scale) return;
    for (int i = 2; i < 102; i++) {
        uint8_t* o = pl + i * PLAYER_SIZE;
        double x = (*(float*)(o + 0x14) + G<int>(G_CAMX)) * g_uw.scale, y = (*(float*)(o + 0x18) + G<int>(G_CAMY)) * g_uw.scale, t = 24 * g_uw.scale;
        if (x > b.x0 - t && x < b.x1 + t && y > b.y0 - 2 * t && y < b.y1 + 2 * t) g_seen[i] = true;
    }
}
static void HiddenFrame() {
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    if (pl && g_worldFrame) for (int i = 2; i < 102; i++) {
        uint8_t* o = pl + i * PLAYER_SIZE;
        int id = *(int16_t*)(o + 0x4fc);
        double x = (*(float*)(o + 0x14) + G<int>(G_CAMX)) * g_uw.scale, y = *(float*)(o + 0x18) + G<int>(G_CAMY), px = x + g_uw.shift, t = 40 * g_uw.scale;
        if (id < 1000 || y < 0 || y > 720 || px < g_uw.visL || px > g_uw.visR) continue;
        Vis& v = g_vis[id];
        if (x > t && x < g_uw.w - t) { v.in++; v.inDrawn += g_seen[i]; }
        else if (x < -t || x > g_uw.w + t) { v.out++; v.outDrawn += g_seen[i];
            if (!g_seen[i] && v.miss.size() < 200) { char t2[32]; sprintf_s(t2, " %d:%d", i, (int)(x / g_uw.scale)); v.miss += t2; } }
    }
    memset(g_seen, 0, sizeof g_seen);
}
static void Births() {
    static int16_t old[102];
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    if (!pl) return;
    double mid = -G<int>(G_CAMX) + 640 - (g_uw.shift - g_uw.m) / g_uw.scale;
    for (int i = 2; i < 102; i++) {
        uint8_t* o = pl + i * PLAYER_SIZE;
        int16_t id = *(int16_t*)(o + 0x4fc);
        if (id != old[i] && g_births) LogLine("[birth] slot %d id %d (was %d) at %.0f, %.0f: %.0f from the middle, cam %d, hp %d state %d", i, id, old[i], *(float*)(o + 0x14), *(float*)(o + 0x18), *(float*)(o + 0x14) - mid, G<int>(G_CAMX), *(int*)(o + 0x4e0), *(int*)(o + 0x668));
        old[i] = id;
    }
}
static int g_iqMode, g_iqVerify, g_iqShots;
static void DebugCommand(char* c) {
    uint8_t* pl = G<uint8_t*>(G_PLAYERS);
    float* pos = pl ? (float*)(pl + G<int>(G_PLAYER) * PLAYER_SIZE + 0x14) : nullptr;
    while (*c == ' ') c++;
    int x = 0, y = 0, id = 0; unsigned va = 0; char t = 'i'; double v = 0;
    if (!strncmp(c, "dump", 4)) g_dump = true;
    else if (!strncmp(c, "hide ", 5)) g_hide = atoi(c + 5);     // hide -2 = nothing
    else if (!strncmp(c, "hud ", 4)) { g_cfg.hudPos = c[4] == 'e' ? 1 : c[4] == 'b' ? 0.5 : 0; HudRecalc(); }
    else if (pos && sscanf(c, "tp %d %d", &x, &y) == 2) { pos[0] = (float)x; pos[1] = (float)y; }   // world pixels, same area
    else if (pos && sscanf(c, "ev %d %d %d", &x, &y, &id) == 3) {   // event number on the tile x, y tiles from the player
        int tx = (int)(pos[0] / 64) + x, ty = (int)(pos[1] / 64) + y;
        if (tx >= 0 && tx < 500 && ty >= 0 && ty < 200) G<int16_t>(0x120d390 + 2 * (tx * 200 + ty)) = (int16_t)id;
    } else if (sscanf(c, "bg %d", &id) == 1) for (int i = 0; i < 450; i++) G<int16_t>(0x123e7d8 + 2 * i) = (int16_t)id;
    else if (sscanf(c, "poke %x %c %lf", &va, &t, &v) == 3) Poke({ va, t, v });
    else if (sscanf(c, "hold %x %c %lf", &va, &t, &v) == 3) g_holds.push_back({ va, t, v });
    else if (sscanf(c, "pan %d", &x) == 1) { g_pan = x; g_panY = pos ? pos[1] : 0; }                 // moves the player x pixels every frame
    else if (!strncmp(c, "ghosts", 6)) { LogLine("[ghosts] %d", g_ghosts); g_ghosts = g_ghostSeen = 0; }
    else if (sscanf(c, "births %d", &x) == 1) g_births = x != 0;
    else if (sscanf(c, "hidden %d", &x) == 1) {
        if (!x) for (auto& v : g_vis) LogLine("[hidden] id %d: drawn inside 16:9 %d of %d frames, on the sides %d of %d; missing at (slot:x, 16:9 = 0..1280)%s", v.first, v.second.inDrawn, v.second.in, v.second.outDrawn, v.second.out, v.second.miss.c_str());
        g_hidden = x != 0; g_vis.clear(); memset(g_seen, 0, sizeof g_seen);
    }
    else if (!strncmp(c, "free", 4)) g_holds.clear();
    else if (sscanf(c, "iq %d", &x) == 1) g_iqMode = x;
    else if (sscanf(c, "iqv %d", &x) == 1) g_iqVerify = x;
    else if (sscanf(c, "iqs %d", &x) == 1) g_iqShots = x;
    else if (sscanf(c, "peek %x", &va) == 1) {
        if (va >= 0x100000 || pl) {
            int* p = (int*)(va < 0x100000 ? pl + G<int>(G_PLAYER) * PLAYER_SIZE + va : VA(va));
            LogLine("[peek] %x: %d %d %d %d (%g %g %g %g)", va, p[0], p[1], p[2], p[3], *(float*)p, *(float*)(p + 1), *(float*)(p + 2), *(float*)(p + 3));
        }
    } else if (!strncmp(c, "objs", 4) && pl) {                  // living objects near the player
        for (int i = 0; i < 102; i++) {
            uint8_t* o = pl + i * PLAYER_SIZE;
            float ox = *(float*)(o + 0x14), oy = *(float*)(o + 0x18);
            if (fabsf(ox - pos[0]) < 1500 && fabsf(oy - pos[1]) < 800 && *(int16_t*)(o + 0x4fc)) LogLine("[obj] %d id %d at %.0f, %.0f", i, *(int16_t*)(o + 0x4fc), ox, oy);
        }
    } else if (strncmp(c, "state", 5)) { LogLine("[cmd] FAIL %.40s", c); return; }
    LogLine("[cmd] OK %.40s: area %d player %.0f, %.0f bg %d cam %d, %d zoom %g room %d..%d", c, G<int>(0x1b23d6c), pos ? pos[0] : 0, pos ? pos[1] : 0, G<int>(G_BGID), G<int>(G_CAMX), G<int>(G_CAMY),
        G<float>(G_ZOOM), g_uw.visL, g_uw.visR);
}
static void DebugPoll(DWORD now) {
    for (auto& x : g_holds) Poke(x);
    Births();
    if (uint8_t* pl = g_pan ? G<uint8_t*>(G_PLAYERS) : nullptr) { float* pos = (float*)(pl + G<int>(G_PLAYER) * PLAYER_SIZE + 0x14); pos[0] += g_pan; pos[1] = g_panY; }
    static DWORD lastCmd = 0, lastCost = 0;
    if (g_costFrame) { g_costDraws = std::max(g_costDraws, g_draws); g_costSide = std::max(g_costSide, g_side); g_draws = g_side = 0; g_cost += g_costFrame; g_costMax = std::max(g_costMax, g_costFrame); g_costFrames++; g_costFrame = 0; }
    if (now - lastCost >= 10000 && g_costFrames) {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f);
        LogLine("[cost] %.3f ms a frame, max %.3f (%d frames), at most %d draws, %d background pieces, %d on the sides, bg %d room %d..%d shift %d cam %d", g_cost * 1000.0 / f.QuadPart / g_costFrames, g_costMax * 1000.0 / f.QuadPart, g_costFrames, g_costDraws, g_costRecs, g_costSide,
            G<int>(G_BGID), g_uw.visL, g_uw.visR, g_uw.shift, G<int>(G_CAMX));
        lastCost = now; g_cost = g_costMax = 0; g_costFrames = g_costDraws = g_costRecs = g_costSide = 0;
    }
    static int lastState = -1;
    if (G<int>(0xc849fc) != lastState) { lastState = G<int>(0xc849fc); LogLine("[state] %d", lastState); }     // 2 = gameplay
    if (now - lastCmd < 250) return;
    lastCmd = now;
    wchar_t path[MAX_PATH + 24];
    lstrcpyW(path, g_gameDir); lstrcatW(path, L"ultrawide_cmd.txt");
    HANDLE h = CreateFileW(path, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    char text[1024] = {}; DWORD n = 0;
    ReadFile(h, text, 1023, &n, nullptr);
    CloseHandle(h); DeleteFileW(path);
    for (char* c = strtok(text, ";\r\n"); c; c = strtok(nullptr, ";\r\n")) DebugCommand(c);
}

// HUD parts on the left and right third move outwards, the middle stays
static int HudShiftOf(const Box& b) {
    double c = (b.x0 + b.x1) / 2 / g_uw.scale;
    return c < 400 ? g_uw.m - g_uw.hudShift : c > 860 ? g_uw.m + g_uw.hudShift : g_uw.m;
}

// A text is drawn letter by letter: all of them move like the whole line, or a line across two thirds is torn apart ("CA  RROT").
int TextShiftOf(double x0, double x1) {                         // game pixels, 0..1280
    const int left = g_uw.m - g_uw.hudShift, mid = g_uw.m, right = g_uw.m + g_uw.hudShift;
    double c = (x0 + x1) / 2;
    if (x1 - x0 > 400) return x0 < 200 && 1280 - x1 > x0 + 200 ? left : x0 > 700 ? right : mid;     // a long line: by the side it starts from
    return c < 400 ? left : c > 860 ? right : mid;
}
static bool g_textOn = false; static int g_textShift = 0;
static void *g_textFn, *g_textRet;
static int HudShift(const Box& b) { return g_textOn ? g_textShift : HudShiftOf(b); }

// A frame of light along the edges of the screen and the backdrop of the options page (it has dark borders): stretched over the wide picture.
static bool StretchFrame(int op, const int* a, int sheet, int* out) {
    if (!g_worldFrame || !(sheet == SHEET_FRAME && op == OP_ROTA && AsF(a[3]) == 0) && !(sheet == SHEET_PAPER && op == OP_EXTEND)) return false;
    Box b = BoxOf(op, a);
    const double tol = 4 * g_uw.scale, lo = g_uw.visL - g_uw.m, k = (double)(g_uw.visR - g_uw.visL) / g_uw.w;     // the visible part of the room
    if (b.x0 > tol || b.x1 < g_uw.w - tol || b.y0 > tol || b.y1 < g_uw.h - tol) return false;
    int e[6] = { (int)floor(lo + b.x0 * k), (int)floor(b.y0), (int)ceil(lo + b.x1 * k), (int)ceil(b.y1), a[4], a[5] };
    if (op == OP_ROTA ? a[6] != 0 : a[0] > a[2]) std::swap(e[0], e[2]);
    memset(out, 0, 11 * sizeof(int));
    memcpy(out, e, sizeof e);
    if (sheet == SHEET_PAPER) BlackSides(g_uw.visL, g_uw.visR, G<int>(D_BLEND), G<int>(D_PARAM));    // narrow room: the panel of the pause menu goes on beside it
    return true;
}

// Going through a door: black squares grow and shrink column by column, 20 x 12 of them = a 16:9 screen (0x70d33d). The mod draws the
// whole wall itself, over the wide picture, in the same time as the game: the wave crosses more columns, a little faster.
static bool g_item = false, g_doors = false, g_doorsDone = false;
static void DrawDoors(const int* first) {
    const float t = G<float>(0x1b258f0);
    const double grow = G<uint8_t>(0x147363c) && !G<uint8_t>(0x11bbe6e) ? 2 : 1;
    const int more = (int)ceil(g_uw.ml / 64);
    int pw = 0, ph = 0;
    o_GetSize(first[4], &pw, &ph);                              // 16 pixels of the sheet, but the game keeps some sheets at half size
    if (pw <= 0) return;
    Area(0, g_uw.wide);
    for (int c = -more; c < 20 + more; c++) for (int row = 0; row < 12; row++) {
        double p = (c + more) * 19.0 / (19 + 2 * more), z, angle;           // the column's place in the wave, 0..19
        if (t <= 280) { z = t * 0.1 - p * 0.5 - row * 0.05; angle = std::max(0.0, 90 - 3 * t + 22 * p); }
        else { z = 4 - (t - 280) * 0.1 + p * 0.5; angle = std::min(std::max(2 * (t - 280) + 90 - 10 * p, 90.0), 180.0); }
        z = std::min(std::max(z, 0.0), 4.0) * grow;
        if (z <= 0) continue;
        int a[11];
        memcpy(a, first, kOps[OP_ROTA].args * 4);
        a[0] = g_uw.m + (int)floor((c * 64 + 32) * g_uw.scale + 0.5); a[1] = (int)floor((row * 64 + 32) * g_uw.scale + 0.5);
        a[2] = AsI((float)(z * g_uw.scale * 16 / pw)); a[3] = AsI((float)(angle * 3.14159265 / 180));
        CallOp(OP_ROTA, a);
    }
}

// ---- every draw call of the game passes here; the arguments are changed in place
static void __cdecl OnDraw(int op, int* a, uint8_t* ret) {
    if (!g_uw.active) return;
    g_draws++;
    Timed timed;
    const int W = g_uw.w, M = g_uw.m, wide = g_uw.wide;
    uint32_t ra = (uint32_t)(ret - g_base) + 0x400000;
    Phase ph = CurPhase();
    if (op == OP_SAVE) { ShiftX(op, a, M); return; }            // thumbnail of a save slot
    int sheet = ra >= 0x407810 && ra < 0x408aa0 ? G<int16_t>(G_SHEET) : -1;
    if (g_dumpNow) LogLine("[draw] %-8s %06X ph%d sheet %d src %d,%d %dx%d args %d %d %d %d blend %d/%d bright %06X by %06X", kOps[op].name, ra, ph, sheet, G<int16_t>(G_SRCX), G<int16_t>(G_SRCY),
        G<int16_t>(G_SRCW), G<int16_t>(G_SRCH), a[0], a[1], a[2], a[3], G<int>(D_BLEND), G<int>(D_PARAM), G<uint32_t>(D_BRIGHT), DrawnBy(a)); if (g_dumpNow && op == OP_ROTA3) LogLine("[draw3] sheet %d scale %.2f x %.2f angle %.2f", sheet, AsF(a[4]), AsF(a[5]), AsF(a[6]));
    if (g_hide >= 0 && sheet == g_hide) a[0] += 100000, a[2] += op == OP_EXTEND ? 100000 : 0;
    if (ra >= 0x4246f0 && ra < 0x424a00) {                      // closing circle around the player
        int s = g_worldFrame ? g_uw.shift : M;
        for (int i : { 0, 2 }) a[i] = a[i] <= 0 ? 0 : a[i] >= W ? wide : a[i] + s;
        Area(0, wide);
        return;
    }
    if (g_doors && op == OP_ROTA) {
        if (!g_doorsDone) { g_doorsDone = true; DrawDoors(a); }
        a[0] -= 100000;                                         // the game's own squares draw nothing
        return;
    }
    const double tol = 4 * g_uw.scale;
    // Fills of the whole screen: some end 2 pixels early (-2 + 1280), and next to their end the picture shows the white neighbour of the sheet
    const bool black = sheet == SHEET_SOLID && (G<int16_t>(G_SRCX) == 64 || !(G<uint32_t>(D_BRIGHT) & 0xffffff));
    int f[11];
    if (StretchFrame(op, a, sheet, f)) {
        bool bg = ph == PH_BG;
        if (bg && g_recOn) Record(OP_EXTEND, f, sheet);
        Area(bg ? std::max(M, g_uw.visL) : g_uw.visL, bg ? std::min(M + W, g_uw.visR) : g_uw.visR);
        ShiftX(OP_EXTEND, f, M);
        CallOp(OP_EXTEND, f);
        a[0] -= 100000;                                         // the game's own call draws nothing
        if (op == OP_EXTEND) a[2] -= 100000;
        return;
    }
    if (ph == PH_BG) {
        if (op == OP_EXTEND && sheet == SHEET_SOLID) {
            Box b = BoxOf(op, a);
            if (b.x0 <= tol && b.x0 > -tol && b.x1 >= W - tol && b.x1 < W + tol) { bool turned = a[0] > a[2]; a[0] = turned ? W + OVER : -OVER; a[2] = turned ? -OVER : W + OVER; }
        }
        // The black under a background may end up to 60 pixels before the edge while the camera zooms; its last column and row show the lighter neighbour of the sheet.
        if (op == OP_EXTEND && black && g_recOn && g_rec.empty() && a[0] < a[2] && a[1] < a[3]) {
            const double near_ = 40 * g_uw.scale;
            if (a[0] <= near_ && a[2] >= W - near_ && a[1] <= near_ && a[3] >= g_uw.h - near_) {
                a[0] = std::min(a[0], -OVER); a[1] = std::min(a[1], -OVER); a[2] = std::max(a[2], W + OVER); a[3] = std::max(a[3], g_uw.h + OVER);
            }
        }
        if (op == OP_EXTEND && ra == 0x40806a && sheet != SHEET_SOLID) CloseSeams(a);
        if (ThinLine(op, a, sheet)) return;
        if (g_recOn && kOps[op].args) Record(op, a, sheet);
        Area(std::max(M, g_uw.visL), std::min(M + W, g_uw.visR));
        ShiftX(op, a, M);
        return;
    }
    if (ph == PH_WORLD) {
        Area(g_uw.visL, g_uw.visR);
        if (op == OP_EXTEND && sheet >= 0 && G<int16_t>(G_SRCW) <= 64) {
            Box b = BoxOf(op, a);
            double t = 40 * g_uw.scale;                         // screen shake moves these too
            if (b.x0 <= t && b.x1 >= W - t && b.x1 - b.x0 >= W - 2) { FullWidth(a); if (black) Area(0, wide); return; }
        }
        if (g_hidden && !FromTiles(DrawnBy(a))) HiddenDraw(BoxOf(op, a));
        ShiftX(op, a, g_worldFrame ? g_uw.shift : M);
        return;
    }
    // menus, dialogs, HUD
    if (op == OP_EXTEND && sheet == SHEET_SOLID) {              // fills that touch an edge go on to the real edge
        Box b = BoxOf(op, a);
        bool across = b.x0 <= tol && b.x1 >= W - tol;
        int s = ph == PH_HUD ? HudShift(b) : M, l = across || b.x0 <= 0 ? 0 : (int)b.x0 + s, r = across || b.x1 >= W ? wide : (int)b.x1 + s;
        Fill(a, l, r);
        bool all = g_worldFrame && !black && across && b.y0 <= tol && b.y1 >= g_uw.h - tol;    // a tint or flash over the game: not on the black sides of a narrow room (black goes on: the HUD can be there)
        Area(all ? g_uw.visL : 0, all ? g_uw.visR : wide);
        return;
    }
    if (g_item) {                                               // "item found": rays and rings go on over the sides
        Area(0, wide);
        ShiftX(op, a, M);
        return;
    }
    if (sheet == SHEET_EDGES && op == OP_EXTEND) {
        Box b = BoxOf(op, a);
        ShiftX(op, a, b.x0 <= tol ? 0 : b.x1 >= W - tol ? 2 * M : M);
        Area(0, wide);
        return;
    }
    if (g_worldFrame && op == OP_EXTEND && sheet == SHEET_MENU && a[0] == 0 && a[1] <= 0 && a[3] >= g_uw.h && a[2] < W / 2) {   // panel of the pause menu: its plain left edge goes on to the edge of the screen
        int c[11] = { 0, a[1], a[2] * 12, a[3], a[4], a[5] };
        Area(0, M);
        CallOp(op, c);
    } else if (g_worldFrame && op == OP_ROTA && (sheet == SHEET_MENU + 1 || sheet == SHEET_MENU + 2) && a[0] <= 0) {            // the dial around its corner
        Area(0, M + W);
        ShiftX(op, a, M);
        return;
    }
    if (g_worldFrame && op == OP_ROTA && (sheet == 186 || sheet == 187)) {          // silhouettes on that backdrop, bigger than the screen
        Area(g_uw.visL, g_uw.visR);
        ShiftX(op, a, M);
        return;
    }
    if (sheet >= 0 && op <= OP_TURN) {
        Box b = BoxOf(op, a);
        bool across = b.x0 <= tol && b.x1 >= W - tol, full = across && b.y0 <= tol && b.y1 >= g_uw.h - tol;
        if (op == OP_EXTEND && (full ? G<int16_t>(G_SRCW) <= 64 || sheet == SHEET_LOWHP : across && g_worldFrame && G<int16_t>(G_SRCW) <= 64)) {   // not full height: the band of a character cut-in
            int l = g_worldFrame ? g_uw.visL : 0, r = g_worldFrame ? g_uw.visR : wide;
            Fill(a, l, r);
            Area(l, r);
            return;
        }
        if (full) {
            if (g_worldFrame) {
                if (sheet == SHEET_FRAME || sheet == SHEET_PAPER) {             // overlay textures
                    Area(0, wide);
                    for (double e : { b.x0, b.x1 }) {
                        int o = op, c[11];
                        memcpy(c, a, kOps[op].args * 4);
                        MirrorX(&o, c, (int)floor(2 * e + 0.5));
                        ShiftX(o, c, M);
                        Area(e == b.x0 ? 0 : M + W, e == b.x0 ? M : wide);
                        CallOp(o, c);
                    }
                } else if (G<int>(D_BLEND) <= 1)                // a picture over the game: black sides, fading with it
                    BlackSides(M, M + W, G<int>(D_BLEND), G<int>(D_PARAM));
            }
        } else if (ph == PH_HUD) {
            ShiftX(op, a, HudShift(b));
            Area(0, wide);
            return;
        }
    } else if (op == OP_BOX && a[0] <= 0 && a[2] >= W) {
        a[2] = wide;
        Area(0, wide);
        return;
    } else if (ph == PH_HUD) {
        ShiftX(op, a, HudShift(BoxOf(op, a)));
        Area(0, wide);
        return;
    }
    Box b = BoxOf(op, a);
    bool cutIn = sheet >= 0 && g_worldFrame && G<int>(0x1b23f4c) > 0 && b.y1 - b.y0 > g_uw.h / 2;     // big portrait sliding across during a character cut-in: not cut at the 16:9 edge
    Area(cutIn ? g_uw.visL : M, cutIn ? g_uw.visR : M + W);
    ShiftX(op, a, M);
}

#define SAVE_REGS __asm pushad __asm pushfd __asm sub esp, 128 __asm movups [esp], xmm0 __asm movups [esp + 16], xmm1 __asm movups [esp + 32], xmm2 \
    __asm movups [esp + 48], xmm3 __asm movups [esp + 64], xmm4 __asm movups [esp + 80], xmm5 __asm movups [esp + 96], xmm6 __asm movups [esp + 112], xmm7
#define LOAD_REGS __asm movups xmm0, [esp] __asm movups xmm1, [esp + 16] __asm movups xmm2, [esp + 32] __asm movups xmm3, [esp + 48] __asm movups xmm4, [esp + 64] \
    __asm movups xmm5, [esp + 80] __asm movups xmm6, [esp + 96] __asm movups xmm7, [esp + 112] __asm add esp, 128 __asm popfd __asm popad

#define DRAW_THUNK(name, op) static __declspec(naked) void name() { SAVE_REGS __asm lea eax, [esp + 168] __asm push dword ptr [esp + 164] __asm push eax __asm push op \
    __asm call OnDraw __asm add esp, 12 LOAD_REGS __asm jmp dword ptr [g_opFn + op * 4] }
DRAW_THUNK(D0, 0) DRAW_THUNK(D1, 1) DRAW_THUNK(D2, 2) DRAW_THUNK(D3, 3) DRAW_THUNK(D4, 4) DRAW_THUNK(D5, 5)
DRAW_THUNK(D6, 6) DRAW_THUNK(D7, 7) DRAW_THUNK(D8, 8) DRAW_THUNK(D9, 9) DRAW_THUNK(D10, 10)
static void* const kDrawThunks[OP_COUNT] = { D0, D1, D2, D3, D4, D5, D6, D7, D8, D9, D10 };

static __declspec(naked) void FreeThunk() {     // cdecl (handle, flag)
    SAVE_REGS
    __asm push dword ptr [esp + 168]
    __asm call KeepPicture
    __asm add esp, 4
    __asm test eax, eax
    __asm jnz kept
    LOAD_REGS
    __asm jmp dword ptr [g_freeFn]
    __asm kept:
    LOAD_REGS
    __asm xor eax, eax
    __asm ret
}

// Calls of the text function in the HUD code: x in xmm1, the letter distance is the first stack argument, ecx = the text. The return address
// is exchanged for the time of the call, so the function sees its stack arguments where they were.
static __declspec(naked) void TextEnd() {
    __asm push eax                                              // place for the real return address
    SAVE_REGS
    __asm mov eax, g_textRet
    __asm mov [esp + 164], eax
    __asm mov g_textRet, 0
    __asm mov g_textOn, 0
    LOAD_REGS
    __asm ret
}
static void __cdecl TextPre(uint8_t* s) {                       // s: what SAVE_REGS has put on the stack
    if (!g_uw.active || g_textRet || CurPhase() != PH_HUD) return;
    const char* text = *(const char**)(s + 156);
    double x = *(float*)(s + 16), step = *(float*)(s + 168);
    if (!text || !(x > -5000 && x < 5000) || !(step > 0 && step < 200)) return;
    int n = (int)strnlen(text, 200);
    g_textShift = TextShiftOf(x, x + n * step * 0.77);         // seen in game: 17 between letters of size 22
    if (g_dumpNow) LogLine("[hudtext] x %.0f step %.1f, %d letters, moved by %d: %.60s", x, step, n, g_textShift, text);
    g_textOn = true;
    g_textRet = *(void**)(s + 164);
    *(void**)(s + 164) = (void*)TextEnd;
}
static __declspec(naked) void TextThunk() {
    SAVE_REGS
    __asm mov eax, esp
    __asm push eax
    __asm call TextPre
    __asm add esp, 4
    LOAD_REGS
    __asm jmp dword ptr [g_textFn]
}

struct Site { uint32_t va; int op; };
static const Site kDrawSites[] = {
    { 0x408065, OP_EXTEND }, { 0x4087df, OP_EXTEND }, { 0x4089de, OP_EXTEND }, { 0x7580ab, OP_EXTEND }, { 0x407e95, OP_GRAPH }, { 0x407fbe, OP_TURN },
    { 0x407f1e, OP_ROTA3 }, { 0x408770, OP_ROTA3 }, { 0x408933, OP_ROTA3 }, { 0x407ee1, OP_ROTA }, { 0x41ae52, OP_STRFONT }, { 0x41af09, OP_STREXT }, { 0x6e32d8, OP_SAVE },
};
struct Group { uint32_t target, from, to; int count, op; };     // all calls of one function
static const Group kTextGroups[] = { { 0x41b9b0, 0x463030, 0x464252, 6 }, { 0x41b9b0, 0x4608a0, 0x46301f, 8 }, { 0x41b9b0, 0x45df50, 0x45fda0, 8 }, { 0x41b9b0, 0x7507d0, 0x750ebe, 1 } };
static const Group kDrawGroups[] = { { 0x762240, 0x401000, 0x761000, 6, OP_BOX }, { 0x763730, 0x401000, 0x761000, 12, OP_LINE }, { 0x7818f0, 0x401000, 0x761000, 14, OP_STR } };

// ---- calls of the frame function that start or end something
enum Kind { K_FRAME, K_BGMAIN, K_BG, K_WEATHER, K_WORLD, K_HUD, K_AFTERWORLD, K_LEAVES, K_LEAVESEND, K_ITEM, K_DOORS };
struct WrapSite { uint32_t va, target; Kind kind; };
static const WrapSite kWraps[] = {
    { 0x75a965, 0x756850, K_FRAME }, { 0x757fd9, 0x734070, K_BGMAIN },
    { 0x758003, 0x41eb10, K_BG }, { 0x5fe9f8, 0x41eb10, K_BG }, { 0x5fed72, 0x41eb10, K_BG },
    { 0x757ff1, 0x70c020, K_BG }, { 0x758272, 0x70c020, K_BG }, { 0x758686, 0x70c020, K_BG },
    { 0x7580ce, 0x7503b0, K_WEATHER }, { 0x7583b1, 0x5ff510, K_WEATHER }, { 0x7583ac, 0x74e770, K_WEATHER }, { 0x758469, 0x72e290, K_BG },
    { 0x758104, 0x48a470, K_LEAVES }, { 0x75825d, 0x70c8b0, K_LEAVESEND },
    { 0x758bfe, 0x48a470, K_WORLD }, { 0x758c11, 0x447290, K_WORLD }, { 0x7588a5, 0x5fc230, K_WORLD }, { 0x463c2a, 0x427450, K_WORLD }, { 0x430674, 0x407810, K_WORLD },
    { 0x7587db, 0x6e3140, K_AFTERWORLD },
    { 0x7588b1, 0x463030, K_HUD }, { 0x7588b6, 0x4608a0, K_HUD }, { 0x7588bb, 0x49c490, K_HUD }, { 0x758ddb, 0x45df50, K_HUD }, { 0x46423c, 0x45df50, K_HUD }, { 0x759551, 0x7507d0, K_HUD },
    { 0x464230, 0x4238b0, K_ITEM }, { 0x70d4ef, 0x407810, K_DOORS },
};
static const int kWrapCount = _countof(kWraps);
static void* g_wrapFn[32];
struct Saved { Phase force; bool forced, cull; };
static Saved g_stack[16];
static int g_sp = 0;

// Fullscreen: no monitor has a mode as wide as our picture, DxLib would switch to a bigger 16:9 one with bars. The game starts as
// a borderless window over the whole screen instead; the option itself stays "fullscreen". The window-size option becomes 0, as the game
// does for its own borderless modes: it applies that size again whenever the options are saved.
enum { G_WINDOWMODE = 0x1af1fa0 };
static bool g_optionBack = false;
static void FullscreenAsBorderless() {
    if (G<int>(G_WINDOWMODE) != 1) return;
    g_optionBack = true;
    G<int>(G_WINDOWMODE) = 2;                                   // window as big as the screen; 3 = the same, but the game saves its options with it at once
    LogLine("fullscreen option: shown as a borderless window");
}
static void OptionBack() {
    if (g_optionBack && G<int>(G_WINDOWMODE) == 2) G<int>(G_WINDOWMODE) = 1;
    g_optionBack = false;
}

// The game applies its "window size" option whenever the options are saved, also when it is a borderless window: 2580x1080 in the middle of
// the desktop. As long as one of the borderless modes is on, the window stays as big as the screen (the game does the same at its start).
static void(__cdecl* o_ApplySize)();
static int(__cdecl* o_WindowSize)(int, int);
static void __cdecl H_ApplySize() {
    int mode = G<int>(G_WINDOWMODE);
    if (!g_uw.active || mode < 1 || mode > 3 || !G<int>(0xca8804) || !G<int>(0xca8858)) { o_ApplySize(); return; }     // no window yet / a real window
    G<int>(0x1b24090) = G<int>(0x1af1fa8);
    o_WindowSize(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
}

// Windows 11 rounds the corners of a borderless window too: the desktop shows through in the bottom corners
static void SquareCorners() {
    static bool done = false;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (done || now - last < 1000) return;                      // the window may get its size after the first frames
    last = now;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM found) -> BOOL {
        RECT r;
        if (!IsWindowVisible(w) || !GetClientRect(w, &r) || r.right < GetSystemMetrics(SM_CXSCREEN) || r.bottom < GetSystemMetrics(SM_CYSCREEN)) return TRUE;
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        auto set = dwm ? (HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD))GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr;
        DWORD dontRound = 1;                                    // DWMWA_WINDOW_CORNER_PREFERENCE = 33; older Windows returns an error
        if (set) set(w, 33, &dontRound, sizeof dontRound);
        *(bool*)found = true;
        return TRUE;
    }, (LPARAM)&done);
}

static void FrameStart() {
    OptionBack();
    if (g_uw.active) SquareCorners();
    ConfigPoll();
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last >= 2000) { last = now; CrashFilterRearm(); }
    if (g_cfg.debug) DebugPoll(now);
    g_dumpNow = g_dump; g_dump = false;
    CameraBack();
    FreeKept();
    g_prevWorld = g_worldFrame;
    g_worldFrame = false; g_forced = false; g_manualBg = false;
    g_bgDepth = 0; g_sp = 0; g_item = g_doors = g_doorsDone = false; g_textOn = false; g_textRet = nullptr;
    g_uw.shift = g_uw.m; g_uw.visL = g_uw.m; g_uw.visR = g_uw.m + g_uw.w; g_uw.camX = G<int>(G_CAMX);   // until the room is drawn
    Cull(false);
}
static void FrameEnd() {
    if (g_hidden) HiddenFrame();
    CameraBack();
    if (!g_worldFrame) BlackSides(g_uw.m, g_uw.m + g_uw.w, 0, 255); // title, pictures: 16:9 with black sides
    if (g_dumpNow) LogLine("[draw] end: world %d shift %d room %d..%d of %d, camera %d", g_worldFrame, g_uw.shift, g_uw.visL, g_uw.visR, g_uw.wide, g_uw.camX);
    g_dumpNow = false;
    Area(0, g_uw.wide);
}

#include "interp.inl"

static void __cdecl WrapPre(int n) {
    if (!g_uw.active) { if (g_cfg.debug && kWraps[n].kind == K_FRAME) DebugPoll(GetTickCount()); return; }   // test commands also work in the 16:9 comparison
    Kind k = kWraps[n].kind;
    if (k == K_FRAME) {
        FrameStart();
        IqBegin();
        return;
    }
    if (g_sp < 16) g_stack[g_sp] = { g_force, g_forced, g_cullWide };
    g_sp++;
    switch (k) {
    case K_BGMAIN: WorldBegin(); g_worldFrame = true; BeginBg(false); break;
    case K_BG: BeginBg(false); break;
    case K_LEAVESEND: if (g_manualBg) { g_manualBg = false; EndBg(); } BeginBg(true); break;
    case K_WEATHER: BeginBg(true); break;
    case K_WORLD: g_forced = true; g_force = PH_WORLD; Cull(true); break;
    case K_HUD: g_forced = true; g_force = PH_HUD; break;
    case K_ITEM: g_forced = true; g_force = PH_UI; g_item = true; break;
    case K_DOORS: g_doors = true; break;
    case K_AFTERWORLD: Cull(false); break;
    default: break;
    }
}
static void __cdecl WrapPost(int n) {
    if (!g_uw.active) return;
    Timed timed;
    Kind k = kWraps[n].kind;
    if (k == K_FRAME) {
        FrameEnd();
        IqEnd();
        return;
    }
    if (g_sp > 0) g_sp--;
    if (g_sp < 16) { g_force = g_stack[g_sp].force; g_forced = g_stack[g_sp].forced; }
    if (k == K_WORLD && g_sp < 16) Cull(g_stack[g_sp].cull);
    switch (k) {
    case K_BGMAIN: case K_BG: case K_WEATHER: case K_LEAVESEND: EndBg(); break;
    case K_LEAVES: g_manualBg = true; BeginBg(false); break;
    case K_ITEM: g_item = false; break;
    case K_DOORS: g_doors = false; break;
    default: break;
    }
}
#define WRAP(n) static __declspec(naked) void W##n() { SAVE_REGS __asm push n __asm call WrapPre __asm add esp, 4 LOAD_REGS __asm call dword ptr [g_wrapFn + n * 4] \
    SAVE_REGS __asm push n __asm call WrapPost __asm add esp, 4 LOAD_REGS __asm ret }
WRAP(0) WRAP(1) WRAP(2) WRAP(3) WRAP(4) WRAP(5) WRAP(6) WRAP(7) WRAP(8) WRAP(9) WRAP(10) WRAP(11) WRAP(12) WRAP(13)
WRAP(14) WRAP(15) WRAP(16) WRAP(17) WRAP(18) WRAP(19) WRAP(20) WRAP(21) WRAP(22) WRAP(23) WRAP(24) WRAP(25) WRAP(26) WRAP(27)
static void* const kWrapThunks[] = { W0, W1, W2, W3, W4, W5, W6, W7, W8, W9, W10, W11, W12, W13, W14, W15, W16, W17, W18, W19, W20, W21, W22, W23, W24, W25, W26, W27 };
static_assert(_countof(kWrapThunks) == _countof(kWraps), "one thunk per call");

// ---- limits inside the object code
// First column of the ground tiles, more of them to the left. Both hooks sit where ALL ways to the loop meet: the game skips its own "one column
// more" in a boss fight with a fixed camera and undoes it with the lowest effects option (1.0.1 changed that place: no tiles on the left there).
static __declspec(naked) void ColsA() {     // 5FDF10: xor esi,esi; mov [ebp-30h],0EEh   (ecx = first column)
    __asm { sub ecx, g_cols
        inc ecx
        xor esi, esi
        mov dword ptr [ebp - 0x30], 0xee
        ret }
}
static __declspec(naked) void ColsB() {     // 5FF998: movzx edx,cx; xor ecx,ecx; test si,si   (si = first column; the flags are read after it)
    __asm { sub esi, g_cols
        inc esi
        movzx edx, cx
        xor ecx, ecx
        test si, si
        ret }
}
static __declspec(naked) void BigL() {      // 5FC840: sub esi, 13; cvtdq2ps xmm0, xmm0
    __asm { sub esi, g_bigL
        cvtdq2ps xmm0, xmm0
        ret }
}
static __declspec(naked) void BigR() {      // 5FC864: add ecx, 14; mov eax, ecx
    __asm { add ecx, g_bigR
        mov eax, ecx
        ret }
}
static __declspec(naked) void RangeEax() {  // "greater" when eax is outside the limits
    __asm { cmp eax, g_glowMin
        jl out_
        cmp eax, g_glowMax
        ret
    out_:
        push eax
        xor eax, eax
        cmp eax, -1
        pop eax
        ret }
}
static __declspec(naked) void RangeEcx() {
    __asm { cmp ecx, g_labelMin
        jl out_
        cmp ecx, g_labelMax
        ret
    out_:
        push eax
        xor eax, eax
        cmp eax, -1
        pop eax
        ret }
}
static __declspec(naked) void WaveL() {     // 4891F0: mov eax, -2; mov [ebp-4], -48
    __asm { mov eax, g_waveX
        mov [ebp - 4], eax
        mov eax, g_waveIdx
        ret }
}
static __declspec(naked) void WaveR() {     // 489388: cmp edi, 1440
    __asm { cmp edi, g_waveEnd
        ret }
}

// Every character sleeps (not drawn, not moving) until it is on the game's own 16:9 screen (-32 < x < 1376, -32 < y < 816), then stays awake.
// Woken here a little outside the wide picture, at its own place; never outside the room (nobody attacks from behind the black sides).
static bool __cdecl WakeWide(uint8_t* o, int x, int y) {
    if (!g_uw.active || y <= -32 || y >= 816 || abs(G<int>(G_CAMX) - g_wakeCam) > 100 || G<int>(G_SNAP) > 0) return false;   // the camera has jumped: the last picture says nothing
    int more = *(int16_t*)(o + 0x4fc) == 1054 ? 256 : 96;       // 1054 creates the town crowd up to 96 px around itself
    return x > std::max(g_wakeLo - more, g_roomLo) && x < std::min(g_wakeHi + more, g_roomHi);
}
static __declspec(naked) void Wake() {      // 5f8f1f: call 40c5b0(1, 1, x, y); esi + edi = the object
    __asm { push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        call g_onScreen
        add esp, 8
        test al, al
        jnz yes
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        lea eax, [esi + edi]
        push eax
        call WakeWide
        add esp, 12
    yes:
        ret }
}
// Beams of bosses are laid piece by piece until the edge of the 16:9 picture, the thin aiming lines before them are cut there too: up to the wide edge.
static __declspec(naked) void BeamOn() {    // 40c570(x = ecx, y = edx, margin): is the point on the screen; the extra pixels count as the edge
    __asm { test ecx, ecx
        jge right_
        add ecx, g_edge
        jle go
        xor ecx, ecx
        jmp go
    right_:
        cmp ecx, 1280
        jle go
        sub ecx, g_edge
        cmp ecx, 1280
        jge go
        mov ecx, 1280
    go:
        jmp g_pointFn }
}
#define RANGE(name, reg, lo, hi) static __declspec(naked) void name() { __asm { __asm cmp reg, lo __asm jl out_ __asm cmp reg, hi __asm ret \
    __asm out_: __asm push eax __asm xor eax, eax __asm cmp eax, -1 __asm pop eax __asm ret } }     // "greater" when outside
RANGE(LineEax, eax, g_lineMin, g_lineMax)
RANGE(LineEdx, edx, g_lineMin, g_lineMax)
RANGE(BeamEcx, ecx, g_beamMin, g_beamMax)
static __declspec(naked) void LineLen() {   // 4308ac: inc ebx; mov [ebp-1ch], ebx; cmp ebx, esi (number of pieces; esi is loaded again afterwards)
    __asm { inc ebx
        mov [ebp - 0x1c], ebx
        push eax
        mov eax, g_curved
        cmp byte ptr [eax], 0
        pop eax
        jne plain                           // this boss bends its lines piece by piece
        cmp esi, 45
        jne n70
        mov esi, g_line45
        jmp plain
    n70:
        cmp esi, 70
        jne plain
        mov esi, g_line70
    plain:
        cmp ebx, esi
        ret }
}
static __declspec(naked) void EdgeL4b() { __asm { neg ecx __asm lea eax, [ecx - 0x20] __asm sub eax, g_edge __asm ret } }
static __declspec(naked) void EdgeR4b() { __asm { lea eax, [ecx + 0x520] __asm add eax, g_edge __asm ret } }
static __declspec(naked) void EdgeL4c() { __asm { mov eax, g_camX __asm mov eax, [eax] __asm add eax, g_edge __asm ret } }
static __declspec(naked) void EdgeR4c() { __asm { add eax, 0x500 __asm add eax, g_edge __asm ret } }
static __declspec(naked) void EdgeL6c() { __asm { add edx, 5 __asm sub edx, g_edge __asm cvtsi2ss xmm0, edx __asm ret } }
static __declspec(naked) void EdgeR6c() { __asm { add eax, 0x4fb __asm add eax, g_edge __asm ret } }
static __declspec(naked) void SpawnNear() { // 5a026f: cmp eax, 640
    __asm { cmp eax, g_spawnNear
        ret }
}

// ---- picture size
static void LimitsOff() {
    g_uw = State();
    g_tileRadius = 853.33331f; g_bigL = 13; g_bigR = 14;
    g_cols = 1; g_colLimit = 1280; g_objMin = 0; g_objMax = 1280; g_textLimit = 1279;
    g_glowMin = -16; g_glowMax = 1296; g_labelMin = -32; g_labelMax = 1312;
    g_waveIdx = -2; g_waveX = -48; g_waveEnd = 1440;
    g_spawnNear = 640; g_crowdFar = 832; g_wakeCam = 1 << 30;
    g_edge = 0; g_lineMin = -96; g_lineMax = 1376; g_beamMin = -1; g_beamMax = 1281; g_line45 = 45; g_line70 = 70;
}
// The launch options -21:9 (a stretched picture, the usual tip on Steam), -16:10 and -4:3 would keep the game from starting in 16:9: ignored on a wide screen
static int g_noOddShape = 0;
static bool WideScreen() { return GetSystemMetrics(SM_CXSCREEN) * 9.0 > GetSystemMetrics(SM_CYSCREEN) * 16.2 && !SimHas("169"); }
static bool SetupSize(int w, int h) {
    LimitsOff();
    if (WideScreen() && G<int>(0x11ae538)) LogLine("launch option for another picture shape (%d wide): ignored", G<int>(0x11ae538));
    int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN);
    if (SimHas("169")) sx = sy * 16 / 9;                        // test: how the installed mod behaves on a 16:9 screen
#ifdef UW_HOST_TEST
    extern int g_testSx, g_testSy;
    sx = g_testSx; sy = g_testSy;
#endif
    double aspect = sy > 0 ? (double)sx / sy : 0;
    if (w < 320 || h < 180 || fabs((double)w / h - 16.0 / 9) > 0.02) { LogLine("mod NOT active: the game's picture is %dx%d, not 16:9", w, h); return false; }
    if (aspect <= 16.0 / 9 + 0.02) { LogLine("mod NOT active: the screen (%dx%d) is not wider than 16:9", sx, sy); return false; }
    g_uw.w = w; g_uw.h = h;
    g_uw.scale = w / 1280.0;
    g_uw.m = (int)floor((h * aspect - w) / 2 + 0.5);
    g_uw.wide = w + 2 * g_uw.m;
    g_uw.ml = g_uw.m / g_uw.scale;
    g_uw.visR = g_uw.wide; g_uw.shift = g_uw.m;
    int e = (int)ceil(2 * g_uw.ml);
    g_cols = 1 + (e + 63) / 64;
    g_colLimit = 1280.0f + 64.0f * g_cols;                      // one more than needed: a fixed boss camera with the lowest effects option draws one less
    g_bigL = 12 + g_cols; g_bigR = 13 + g_cols;
    g_tileRadius = (float)std::max(853.33331, sqrt((768.0 + e) * (768.0 + e) + 488.0 * 488.0));
    g_glowMin = -16 - e; g_glowMax = 1296 + e; g_labelMin = -32 - e; g_labelMax = 1312 + e;
    g_objMin = (float)-e; g_objMax = 1280.0f + e;
    g_spawnNear = 640 + e + 160;                                // same place, only earlier: 96 = how far they are spread, 64 = half a character
    g_crowdFar = (float)(g_spawnNear + 192);                    // the game's own gap between the two: nobody is removed right after appearing
    g_edge = e; g_lineMin = -96 - e; g_lineMax = 1376 + e; g_beamMin = -1 - e; g_beamMax = 1281 + e;
    g_line45 = (1280 + e + 720) / 18 + 1; g_line70 = (1280 + e + 720) / 20 + 1;   // pieces of 18 and 20 px: across the whole picture from any corner (drawing stops at the edge)
    g_uw.active = true;
    HudRecalc();
    LogLine("mod active: picture %dx%d -> %dx%d (screen %dx%d), %d more pixels on each side, HUD %s moved by %d", w, h, g_uw.wide, h, sx, sy, g_uw.m, HudModeName(), g_uw.hudShift);
    return true;
}
void HudRecalc() {
    double avail = g_uw.m;
    if (g_cfg.hudAspect > 0) avail = std::min(std::max((g_uw.h * g_cfg.hudAspect - g_uw.w) / 2, 0.0), (double)g_uw.m);
    g_uw.hudShift = (int)floor(avail * g_cfg.hudPos + 0.5);
}

static int __cdecl H_SetGraphMode(int w, int h, int bits, int hz) {
    if (!SetupSize(w, h)) return o_SetGraphMode(w, h, bits, hz);
    int r = o_SetGraphMode(g_uw.wide, h, bits, hz);
    LogLine("SetGraphMode(%d, %d, %d, %d) = %d", g_uw.wide, h, bits, hz, r);
    if (r == 0) { FullscreenAsBorderless(); return r; }
    LogLine("mod NOT active: the wide picture was refused");
    LimitsOff();
    return o_SetGraphMode(w, h, bits, hz);
}
static int __cdecl H_MakeScreen(int w, int h, int alpha) {
    int r = o_MakeScreen(g_uw.active && w == g_uw.w ? g_uw.wide : w, h, alpha);
    LogLine("second picture %dx%d = %d", g_uw.active ? g_uw.wide : w, h, r);
    return r;
}
static int __cdecl H_SetScreen(int handle) {
    int r = o_SetScreen(handle);        // resets the drawing area
    g_areaL = g_areaR = -1;
    if (g_uw.active) Area(0, g_uw.wide);
    return r;
}
static int __cdecl H_CopyScreen(int x, int y, int handle, int trans, int tx, int ty) {
    if (g_uw.active) Area(0, g_uw.wide);
    return o_CopyScreen(x, y, handle, trans, tx, ty);
}

static int __cdecl H_FillMask(int x0, int y0, int x1, int y1, int mask) {   // bands that cover a character cut-in; the mask is as wide as the picture
    if (g_uw.active && x0 <= 0 && x1 >= g_uw.w - 1) x1 = g_uw.wide;
    return o_FillMask(x0, y0, x1, y1, mask);
}

// ---- installation: everything is checked first, then changed
struct Patch { uint32_t va; int len; uint8_t bytes[16]; };
static std::vector<Patch> g_patches;
static int g_bad = 0;
static void Fail(uint32_t va, const char* what) { if (g_bad++ < 20) LogLine("NOT hooked: %06X %s", va, what); }
static void PlanCall(uint32_t va, uint32_t target, void* fn) {
    uint8_t* p = VA(va);
    if (p[0] != 0xe8 || p + 5 + *(int*)(p + 1) != VA(target)) { Fail(va, "is not the expected call"); return; }
    Patch x = { va, 5, { 0xe8 } };
    int rel = (int)((uint8_t*)fn - (p + 5));
    memcpy(x.bytes + 1, &rel, 4);
    g_patches.push_back(x);
}
static void PlanCode(uint32_t va, const char* expect, int len, void* fn) {     // code -> call + nops
    uint8_t* p = VA(va);
    if (memcmp(p, expect, len)) { Fail(va, "has other code"); return; }
    Patch x = { va, len, { 0xe8 } };
    int rel = (int)((uint8_t*)fn - (p + 5));
    memcpy(x.bytes + 1, &rel, 4);
    memset(x.bytes + 5, 0x90, len - 5);
    g_patches.push_back(x);
}
static void PlanConst(uint32_t va, const char* opcode, int n, uint32_t target, float value, float* mine) {  // memory operand -> our number
    uint8_t* p = VA(va);
    if (memcmp(p, opcode, n) || *(uint8_t**)(p + n) != VA(target) || *(float*)VA(target) != value) { Fail(va, "does not read the expected number"); return; }
    Patch x = { va + n, 4, {} };
    memcpy(x.bytes, &mine, 4);
    g_patches.push_back(x);
}
static void PlanGlobal(uint32_t va, int n, uint32_t target, void* mine) {     // the address in an instruction -> our variable
    uint8_t* p = VA(va);
    if (*(uint8_t**)(p + n) != VA(target)) { Fail(va, "does not read the expected variable"); return; }
    Patch x = { va + (uint32_t)n, 4, {} };
    memcpy(x.bytes, &mine, 4);
    g_patches.push_back(x);
}
static void PlanInt(uint32_t va, int value, int mine) {        // number inside an instruction -> our number
    if (*(int*)VA(va) != value) { Fail(va, "has another number"); return; }
    Patch x = { va, 4, {} };
    memcpy(x.bytes, &mine, 4);
    g_patches.push_back(x);
}

// SteamStub decrypts the code after its own start: is it there yet?
bool CodeReady() {
#ifdef UW_HOST_TEST
    g_base = g_testBase;
#else
    g_base = (uint8_t*)GetModuleHandleW(nullptr);
#endif
    auto* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x1be9d10 - 0x400000) return false;
    uint8_t* p = VA(0x437d18);
    return p[0] == 0xe8 && p + 5 + *(int*)(p + 1) == VA(0x774780);
}

bool InstallMod() {
#ifdef UW_HOST_TEST
    g_base = g_testBase;
#else
    g_base = (uint8_t*)GetModuleHandleW(nullptr);
#endif
    g_patches.clear(); g_bad = 0;
    auto* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x1be9d10 - 0x400000) { LogLine("mod NOT active: another version of the game (image size %X)", nt->OptionalHeader.SizeOfImage); return false; }
    for (int i = 0; i < OP_COUNT; i++) g_opFn[i] = VA(kOps[i].va);
    *(void**)&o_SetBlend = VA(0x773f50); *(void**)&o_SetBright = VA(0x773fe0); *(void**)&o_SetMode = VA(0x7740a0); *(void**)&o_SetArea = VA(0x773b60);
    *(void**)&o_SetScreen = VA(0x7740e0); *(void**)&o_GetSize = VA(0x766110); *(void**)&o_SetGraphMode = VA(0x774780); *(void**)&o_MakeScreen = VA(0x773290);
    *(void**)&o_CopyScreen = VA(0x7647c0); *(void**)&o_FillMask = VA(0x7b8050);

    for (auto& s : kDrawSites) PlanCall(s.va, kOps[s.op].va, kDrawThunks[s.op]);
    for (auto& g : kDrawGroups) {
        int n = 0;
        for (uint32_t va = g.from; va < g.to - 5; va++) {
            uint8_t* p = VA(va);
            if (p[0] == 0xe8 && p + 5 + *(int*)(p + 1) == VA(g.target)) { PlanCall(va, g.target, kDrawThunks[g.op]); n++; }
        }
        if (n != g.count) Fail(g.target, "has another number of calls");
    }
    for (int i = 0; i < kWrapCount; i++) { g_wrapFn[i] = VA(kWraps[i].target); PlanCall(kWraps[i].va, kWraps[i].target, kWrapThunks[i]); }
    g_textFn = VA(0x41b9b0);
    for (auto& g : kTextGroups) {
        int n = 0;
        for (uint32_t va = g.from; va < g.to - 5; va++) {
            uint8_t* p = VA(va);
            if (p[0] == 0xe8 && p + 5 + *(int*)(p + 1) == VA(g.target)) { PlanCall(va, g.target, TextThunk); n++; }
        }
        if (n != g.count) Fail(g.from, "has another number of texts");
    }
    *(void**)&o_ApplySize = VA(0x402fc0); *(void**)&o_WindowSize = VA(0x77acc0);
    for (uint32_t va : { 0x437d7bu, 0x7102e4u, 0x40315du, 0x43480du, 0x70fccdu, 0x4031f6u }) PlanCall(va, 0x402fc0, H_ApplySize);
    if (WideScreen()) PlanGlobal(0x437cbf, 2, 0x11ae538, &g_noOddShape);
    PlanCall(0x437d18, 0x774780, H_SetGraphMode);
    PlanCall(0x759ce9, 0x773290, H_MakeScreen);
    for (uint32_t va : { 0x73b7f8u, 0x73d1bfu, 0x757f1cu, 0x757fc7u, 0x75803fu, 0x7586aau, 0x759cf5u }) PlanCall(va, 0x7740e0, H_SetScreen);
    for (uint32_t va : { 0x73d1e0u, 0x7586cbu }) PlanCall(va, 0x7647c0, H_CopyScreen);
    g_freeFn = VA(0x761fc0);
    for (uint32_t va : { 0x407679u, 0x4077c2u, 0x40b9f4u }) PlanCall(va, 0x761fc0, FreeThunk);
    for (uint32_t va : { 0x41c3feu, 0x41c44cu }) PlanCall(va, 0x7b8050, H_FillMask);
    PlanCode(0x5fdf10, "\x33\xf6\xc7\x45\xd0\xee\x00\x00\x00", 9, ColsA);
    PlanCode(0x5ff998, "\x0f\xb7\xd1\x33\xc9\x66\x85\xf6", 8, ColsB);
    PlanCode(0x447780, "\x83\xf8\xf0\x7c\x14\x3d\x10\x05\x00\x00", 10, RangeEax);
    PlanCode(0x48d320, "\x83\xf9\xe0\x0f\x8c\x84\x01\x00\x00\x81\xf9\x20\x05\x00\x00", 15, RangeEcx);
    PlanCode(0x4891f0, "\xb8\xfe\xff\xff\xff\xc7\x45\xfc\xd0\xff\xff\xff", 12, WaveL);
    PlanCode(0x489388, "\x81\xff\xa0\x05\x00\x00", 6, WaveR);
    for (uint32_t va : { 0x48954au, 0x48971cu }) PlanInt(va, 1280, 2560);       // the same boss: its beam, 1280 long to the right or left
    for (uint32_t va : { 0x489623u, 0x489711u }) PlanInt(va, -1280, -2560);
    g_pointFn = VA(0x40c570); g_curved = VA(0x1b240a4); g_camX = (int*)VA(G_CAMX);
    for (uint32_t va : { 0x4ad9d9u, 0x4b5191u, 0x4ccbe5u, 0x506464u, 0x516f8cu, 0x54d4d3u, 0x5d6c89u, 0x649cceu, 0x67baacu, 0x685001u, 0x6cab9bu, 0x6cb88bu }) PlanCall(va, 0x40c570, BeamOn);
    PlanCode(0x523980, "\x83\xf9\xff\x0f\x8c\x8e\x00\x00\x00\x81\xf9\x01\x05\x00\x00", 15, BeamEcx);
    PlanCode(0x5b06fa, "\x83\xf9\xff\x7c\x14\x81\xf9\x01\x05\x00\x00", 11, BeamEcx);
    PlanCode(0x4b527a, "\xf7\xd9\x8d\x41\xe0", 5, EdgeL4b);
    PlanCode(0x4b528b, "\x8d\x81\x20\x05\x00\x00", 6, EdgeR4b);
    if (*VA(0x4ccc30) != 0xa1 || *(uint8_t**)VA(0x4ccc31) != VA(G_CAMX)) Fail(0x4ccc30, "does not read the camera");
    else PlanCode(0x4ccc30, (const char*)VA(0x4ccc30), 5, EdgeL4c);
    PlanCode(0x4ccc44, "\x05\x00\x05\x00\x00", 5, EdgeR4c);
    for (uint32_t va : { 0x6ca9abu, 0x6cb761u }) PlanCode(va, "\x83\xc2\x05\xf3\x0f\x2a\xc2", 7, EdgeL6c);
    for (uint32_t va : { 0x6ca9cau, 0x6cb780u }) PlanCode(va, "\x05\xfb\x04\x00\x00", 5, EdgeR6c);
    PlanCode(0x430596, "\x83\xf8\xa0\x0f\x8c\xda\x00\x00\x00\x3d\x60\x05\x00\x00", 14, LineEax);
    PlanCode(0x430838, "\x83\xfa\xa0\x7c\x15\x81\xfa\x60\x05\x00\x00", 11, LineEdx);
    PlanCode(0x430886, "\x83\xfa\xa0\x7c\x21\x81\xfa\x60\x05\x00\x00", 11, LineEdx);
    PlanCode(0x4308ac, "\x43\x89\x5d\xe4\x3b\xde", 6, LineLen);
    PlanCode(0x5fc840, "\x83\xee\x0d\x0f\x5b\xc0", 6, BigL);
    PlanCode(0x5fc864, "\x83\xc1\x0e\x8b\xc1", 5, BigR);
    PlanConst(0x5fe04d, "\xf3\x0f\x59\x15", 4, 0xaa4bc4, 853.33331f, &g_tileRadius);
    for (uint32_t va : { 0x5ffc4du, 0x5ffce3u, 0x600280u, 0x6007b7u, 0x6009c4u, 0x600af0u }) PlanConst(va, "\xf3\x0f\x59\x0d", 4, 0xaa4bc4, 853.33331f, &g_tileRadius);
    PlanConst(0x5fdeb1, "\xf3\x0f\x10\x0d", 4, 0xaa4d58, 1280, &g_colLimit);
    PlanConst(0x5ff918, "\xf3\x0f\x10\x05", 4, 0xaa4d58, 1280, &g_colLimit);
    PlanConst(0x451e1d, "\x0f\x2f\x05", 3, 0xaa2d6c, 0, &g_objMin);
    PlanConst(0x451e2a, "\xf3\x0f\x10\x0d", 4, 0xaa4d58, 1280, &g_objMax);
    g_onScreen = VA(0x40c5b0);
    PlanCall(0x5f8f1f, 0x40c5b0, Wake);
    PlanCode(0x5a026f, "\x3d\x80\x02\x00\x00", 5, SpawnNear);
    PlanConst(0x4bcc61, "\x0f\x2f\x05", 3, 0xaa4ba4, 832, &g_crowdFar);
    PlanConst(0x41ba12, "\x0f\x2f\x0d", 3, 0xaa4d54, 1279, &g_textLimit);
    if (SimHas("bytes")) Fail(0, "(simulated)");
    if (g_bad) { LogLine("mod NOT active: %d places differ (another version of the game?), nothing was changed", g_bad); return false; }
    if (!g_cfg.enabled) { LogLine("mod NOT active: Enabled=0"); return false; }

    DWORD old, old2;
    uint8_t* text = VA(0x401000);
    if (!VirtualProtect(text, 0x761000 - 0x401000, PAGE_EXECUTE_READWRITE, &old)) { LogLine("mod NOT active: the code cannot be written (%lu)", GetLastError()); return false; }
    for (auto& p : g_patches) memcpy(VA(p.va), p.bytes, p.len);
    VirtualProtect(text, 0x761000 - 0x401000, old, &old2);
    FlushInstructionCache(GetCurrentProcess(), text, 0x761000 - 0x401000);
    LogLine("SELFTEST hooks: %d places changed, 0 missing", (int)g_patches.size());
    g_rec.reserve(2048);
    if (g_cfg.fps > 60 && WideScreen()) IqInstall();         // without the wide picture nothing of it would run

    // DxLib loads winmm.dll at the latest while it starts; the size may already be chosen by then
    if (G<int>(D_INIT) == 0 && G<int>(D_MAINW) == G<int>(G_W) && G<int>(G_W) > 0) {
        LogLine("the picture size was set before the mod was loaded, setting it again");
        H_SetGraphMode(G<int>(G_W), G<int>(G_H), G<int>(D_BITS), G<int>(D_HZ));
    } else if (G<int>(D_INIT) != 0) LogLine("mod NOT active: loaded after the game's graphics were started");
    return true;
}

#ifdef UW_HOST_TEST
void TestSetOp(int op, void* f) { g_opFn[op] = f; }
void TestFns(void* area, void* size) { *(void**)&o_SetArea = area; *(void**)&o_GetSize = size; }
void TestDraw(int op, int* a, uint32_t ra) { OnDraw(op, a, VA(ra)); }
void TestPhase(int what) {
    switch (what) { case 0: FrameStart(); break; case 1: WorldBegin(); g_worldFrame = true; break; case 2: BeginBg(false); break; case 3: EndBg(); break; case 4: FrameEnd(); break;
    case 5: g_forced = true; g_force = PH_HUD; break; case 6: g_forced = false; break; case 8: g_doors = true; break; case 9: g_doors = false; break; }
}
#endif
#ifdef UW_HOST_TEST
void TestWrapFn(int n, void* f) { g_wrapFn[n] = f; }
void TestMask(void* f) { *(void**)&o_FillMask = f; }
uint32_t TestParamVa() { return D_PARAM; }
// Fps=120: cur = x, y, kind of picture of each sprite; out = the place in the last call it was linked to (x, y, linked). Returns the milliseconds.
double TestPair(const int* cur, int nCur, int* out, bool first) {
    auto make = [](std::vector<IqOp>& v, const int* s, int n) {
        v.clear();
        for (int i = 0; i < n; i++) { IqOp o = {}; o.e = E_ROTA; o.text = -1; o.ph = PH_WORLD; o.key = s[i * 3 + 2]; o.a[0] = s[i * 3]; o.a[1] = s[i * 3 + 1]; o.a[2] = AsI(1.0f); v.push_back(o); }
    };
    if (first) g_iqOld.clear();
    make(g_iq, cur, nCur);
    g_iqAt.zoom = 1;
    LONGLONG t = Now();
    IqPair();
    double ms = IqMs(Now() - t);
    for (int i = 0; i < nCur; i++) { out[i * 3] = g_iq[i].p[0]; out[i * 3 + 1] = g_iq[i].p[1]; out[i * 3 + 2] = g_iq[i].paired; }
    std::swap(g_iq, g_iqOld);
    for (IqOp& o : g_iqOld) o.paired = o.shift = false;
    return ms;
}
// Pictures inside each other at one place, each growing a little every tick (background 108): out = the size each one was linked to, -1 = new.
void TestRings(const float* size, int n, int x, float* out, bool first) {
    if (first) g_iqOld.clear();
    g_iq.clear(); g_iqAt.zoom = 1;
    for (int i = 0; i < n; i++) { IqOp o = {}; o.e = E_ROTA; o.text = -1; o.ph = PH_BG; o.key = 9; o.a[0] = x; o.a[1] = 744; o.a[2] = AsI(size[i]); g_iq.push_back(o); }
    IqPair();
    for (int i = 0; i < n; i++) out[i] = g_iq[i].paired ? AsF(g_iq[i].p[2]) : -1;
    std::swap(g_iq, g_iqOld);
    for (IqOp& o : g_iqOld) o.paired = o.shift = false;
}
void TestBeam(const float* v, int n, float* out, bool first) {   // v: x, y, angle of each piece; out: x, y halfway-source, linked
    if (first) g_iqOld.clear();
    g_iq.clear(); g_iqAt.zoom = 1;
    for (int i = 0; i < n; i++) { IqOp o = {}; o.e = E_ROTA; o.text = -1; o.ph = PH_WORLD; o.key = 9; o.a[0] = (int)v[i * 3]; o.a[1] = (int)v[i * 3 + 1]; o.a[2] = AsI(1.875f); o.a[3] = AsI(v[i * 3 + 2]); g_iq.push_back(o); }
    IqPair();
    for (int i = 0; i < n; i++) { out[i * 3] = (float)g_iq[i].p[0]; out[i * 3 + 1] = (float)g_iq[i].p[1]; out[i * 3 + 2] = g_iq[i].paired; }
    std::swap(g_iq, g_iqOld);
    for (IqOp& o : g_iqOld) o.paired = o.shift = false;
}
int TestList(bool on) { if (on) { g_iqMode = 2; G<int>(0x14736cc) = 1; IqBegin(); return g_iqRec; } int n = (int)g_iq.size(); g_iqRec = false; g_iq.clear(); return n; }
bool TestFpsInstall() { return IqInstall(); }
int TestGuard(double ms, int ticks, int* paused) {              // how often 120 pictures were given up, and for how many ticks
    static IqGuard g; int n = 0;
    if (ms <= 0) { g = IqGuard(); return 0; }
    for (int i = 0; i < ticks; i++) { n += g.Tick(ms); *paused += g.pause > 0; }
    return n;
}
void TestFree(void* f) { g_freeFn = f; }
void TestText(void* f) { g_textFn = f; }
void TestSize(void* apply, void* size) { *(void**)&o_ApplySize = apply; *(void**)&o_WindowSize = size; }
#endif
