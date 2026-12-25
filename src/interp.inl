// Fps=120: 120 pictures per second, the game's logic stays at 60 steps.
// The game's frame function runs once per tick. Every DxLib call that draws or changes the drawing state is put on a list instead of being
// drawn; at the flip the list is played twice: halfway between the last tick and this one, then as the game wanted it (exact picture).
// Anything the list cannot hold (reading the screen back, a flip in the middle) plays the list at once and gives up blending for that tick.
enum : int { IQ_DRAW, IQ_SET, IQ_FREE, IQ_FLUSH, IQ_FLIP };
struct Entry { uint32_t va; int len, args, kind, op; const char* start; };       // len = whole instructions at the start, at least 5 bytes
enum { E_EXTEND, E_ROTA, E_ROTA3, E_GRAPH, E_TURN, E_LINE, E_BOX, E_TEXT, E_SAVE, E_BLEND, E_BRIGHT, E_MODE, E_AREA, E_SCREEN, E_MASKON, E_MASKFILL, E_MASKOFF, E_FREE, E_FLIP, E_COPY, E_COUNT };
static const Entry kEntries[E_COUNT] = {
    { 0x762610, 6, 6, IQ_DRAW, OP_EXTEND, "\x55\x8b\xec\x83\xec\x28" }, { 0x764ff0, 6, 8, IQ_DRAW, OP_ROTA, "\x55\x8b\xec\x83\xec\x5c" },
    { 0x764a30, 9, 11, IQ_DRAW, OP_ROTA3, "\x55\x8b\xec\x51\xf3\x0f\x10\x4d\x20" }, { 0x7630a0, 6, 4, IQ_DRAW, OP_GRAPH, "\x55\x8b\xec\x83\xec\x1c" },
    { 0x765b60, 10, 4, IQ_DRAW, OP_TURN, "\x55\x8b\xec\x83\x3d" }, { 0x763730, 6, 6, IQ_DRAW, OP_LINE, "\x55\x8b\xec\x8b\x45\x1c" },
    { 0x762240, 7, 6, IQ_DRAW, OP_BOX, "\x55\x8b\xec\x83\x7d\x1c\x00" }, { 0x781dc0, 9, 7, IQ_DRAW, OP_STREXT, "\x55\x8b\xec\x81\xec\x14\x04\x00\x00" },
    { 0x773420, 9, 9, IQ_FLUSH, -1, "\x55\x8b\xec\x81\xec\x14\x04\x00\x00" }, { 0x773f50, 9, 2, IQ_SET, -1, "\x55\x8b\xec\x8b\x0d" },
    { 0x773fe0, 10, 3, IQ_SET, -1, "\x55\x8b\xec\x0f\xb6\x05" }, { 0x7740a0, 6, 1, IQ_SET, -1, "\x55\x8b\xec\x8b\x45\x08" },
    { 0x773b60, 6, 4, IQ_SET, -1, "\x55\x8b\xec\x83\xec\x14" }, { 0x7740e0, 9, 1, IQ_SET, -1, "\x55\x8b\xec\x81\xec\x88\x00\x00\x00" },
    { 0x7b7f60, 7, 0, IQ_DRAW, -1, "\x83\x3d" }, { 0x7b8050, 6, 5, IQ_DRAW, -1, "\x55\x8b\xec\x83\xec\x50" }, { 0x7b7fd0, 7, 0, IQ_DRAW, -1, "\x83\x3d" },
    { 0x761fc0, 6, 2, IQ_FREE, -1, "\x55\x8b\xec\xff\x75\x08" }, { 0x7711b0, 6, 0, IQ_FLIP, -1, "\x55\x8b\xec\x83\xec\x18" },
    { 0x7647c0, 10, 6, IQ_DRAW, -1, "\x55\x8b\xec\x83\x3d" },
};
static void* g_iqTramp[E_COUNT];
// g_iqKey (ultrawide.cpp): set by the mod around its own copies

struct IqOp { int e; int a[11]; uint32_t key, src; int ph, ox, oy, text; bool known, paired, shift; int p[11]; uint32_t ra, by; int sheet; float vx, vy; };     // vx, vy: move since the tick before, in the room
static std::vector<IqOp> g_iq, g_iqOld;
static std::vector<std::string> g_iqText, g_iqTextOld;
static std::vector<int> g_iqFree;
static LONGLONG g_iqFreePx = 0;                                 // pixels waiting to be freed
static bool g_iqRec = false, g_iqReady = false, g_iqPlay = false, g_iqDirect = false, g_iqBlendOk = false;
// g_iqMode:                                     // 0 off, 1 list played once (test), 2 blended, two pictures per tick
static int g_iqVerified = 0;                                    // [Debug] pictures to compare: the game's own against the played list
static DWORD g_iqThread = 0;
static struct { PenState pen; int area[4], bg[3], camx, camy, state, area_, world; float zoom; } g_iqAt, g_iqAtOld;
static LONGLONG g_iqT0 = 0;
static struct { int ticks, flips, direct, cut, late, pairs, still, lone, ops, calls; double pair, play, first; double worst; LONGLONG t; } g_iqStat;

static double IqMs(LONGLONG d) { static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f); return d * 1000.0 / f.QuadPart; }
static LONGLONG IqTicks(double ms) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (LONGLONG)(ms * f.QuadPart / 1000); }
static void IqWait(LONGLONG until) {
    static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2, TIMER_ALL_ACCESS);    // 2 = high resolution, Windows 10 1803 and later
    for (;;) {
        double left = IqMs(until - Now());
        if (left <= 0) return;
        if (left > 1.5 && timer) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((left - 1) * 10000);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 50);
        } else if (left > 2.5) Sleep(1);                         // the game itself has set the system timer to 1 ms
        else YieldProcessor();
    }
}

// Typed calls, no __asm: the compiler does not know that a call inside __asm changes the xmm registers and kept "t" in one (12-24: x of the last tick).
template <class... T> static void IqGo(void* f, T... v) { ((int(__cdecl*)(T...))f)(v...); }
static void IqCall(int e, const int* a) {
    void* f = g_iqTramp[e];
    switch (kEntries[e].args) {
    case 0: IqGo(f); break;
    case 1: IqGo(f, a[0]); break;
    case 2: IqGo(f, a[0], a[1]); break;
    case 3: IqGo(f, a[0], a[1], a[2]); break;
    case 4: IqGo(f, a[0], a[1], a[2], a[3]); break;
    case 5: IqGo(f, a[0], a[1], a[2], a[3], a[4]); break;
    case 6: IqGo(f, a[0], a[1], a[2], a[3], a[4], a[5]); break;
    case 7: IqGo(f, a[0], a[1], a[2], a[3], a[4], a[5], a[6]); break;
    case 8: IqGo(f, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]); break;
    case 9: IqGo(f, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]); break;
    case 11: IqGo(f, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); break;
    }
}
static void IqPlay(double t) {                                  // t: 0.5 = halfway, 1 = this tick
    g_iqPlay = true;
    SetState(g_iqAt.pen);
    o_SetArea(g_iqAt.area[0], g_iqAt.area[1], g_iqAt.area[2], g_iqAt.area[3]);
    for (const IqOp& o : g_iq) {
        int a[11];
        const bool blend = t < 1 && (o.paired || o.shift);
        memcpy(a, o.a, sizeof a);
        if (o.text >= 0) a[2] = (int)g_iqText[o.text].c_str();
        if (blend) {
            const int op = kEntries[o.e].op, n = op == OP_EXTEND || op == OP_LINE || op == OP_BOX ? 4 : 2;
            for (int i = 0; i < n; i++) a[i] = o.p[i] + (int)floor((o.a[i] - o.p[i]) * t + 0.5);
            auto mid = [&](int i) { a[i] = AsI((float)(AsF(o.p[i]) + (AsF(o.a[i]) - AsF(o.p[i])) * t)); };
            if (op == OP_ROTA) { mid(2); mid(3); }
            if (op == OP_ROTA3) { mid(4); mid(5); mid(6); }
        }
        IqCall(o.e, a);
    }
    g_iqPlay = false;
}
static void IqFreeAll() {
    g_iqPlay = true;
    for (int h : g_iqFree) { int a[2] = { h, 0 }; IqCall(E_FREE, a); }
    g_iqFree.clear(); g_iqFreePx = 0;
    g_iqPlay = false;
}
static void IqFlush() {                                         // the rest of this tick is drawn directly
    g_iqRec = g_iqReady = false;
    if (!g_iqDirect) IqPlay(1);
    g_iq.clear(); g_iqText.clear(); g_iqOld.clear(); g_iqTextOld.clear();
    IqFreeAll();
    g_iqStat.direct++;
}

// ---- which picture of the last tick is this one
static bool IqWide(const IqOp& o) { int op = kEntries[o.e].op; return (op == OP_EXTEND || op == OP_BOX) && abs(o.a[2] - o.a[0]) >= g_uw.w - 8; }
static void IqMid(const IqOp& o, double* x, double* y) {
    int op = kEntries[o.e].op;
    if (op == OP_EXTEND || op == OP_LINE || op == OP_BOX) { *x = (o.a[0] + o.a[2]) / 2.0; *y = (o.a[1] + o.a[3]) / 2.0; }
    else { *x = o.a[0]; *y = o.a[1]; }
}
static float IqSize(const IqOp& o) {
    const int op = kEntries[o.e].op;
    if (op == OP_EXTEND || op == OP_LINE || op == OP_BOX) return (float)abs(o.a[2] - o.a[0]) + (float)abs(o.a[3] - o.a[1]);
    float s = op == OP_ROTA ? fabsf(AsF(o.a[2])) : op == OP_ROTA3 ? fabsf(AsF(o.a[4])) + fabsf(AsF(o.a[5])) : 1;
    return s >= 0 && s < 1e9f ? s : 1;
}
static float IqAngle(const IqOp& o) {
    const int op = kEntries[o.e].op;
    float r = op == OP_ROTA ? AsF(o.a[3]) : op == OP_ROTA3 ? AsF(o.a[6]) : 0;
    return fabsf(r) < 1e6f ? r : 0;
}
static float IqTurn(float a, float b) { float d = fmodf(fabsf(a - b), 6.2831853f); return d > 3.14159265f ? 6.2831853f - d : d; }  // 0..pi
static void IqLink(IqOp& c, const IqOp& p) {
    const int op = kEntries[c.e].op;
    c.paired = c.known = true;
    memcpy(c.p, c.a, sizeof c.p);
    auto turned = [](int v, int w) { return (v < 0) != (w < 0); };
    if (op == OP_EXTEND || op == OP_LINE || op == OP_BOX) {
        int cw = c.a[2] - c.a[0], ch = c.a[3] - c.a[1], pw = p.a[2] - p.a[0], h = p.a[3] - p.a[1];
        bool alike = !turned(cw, pw) && !turned(ch, h) && abs(cw - pw) <= std::max(4, abs(cw) / 2) && abs(ch - h) <= std::max(4, abs(ch) / 2) && c.src == p.src;
        if (alike) memcpy(c.p, p.a, 4 * sizeof(int));
        else {
            double cx, cy, px, py;
            IqMid(c, &cx, &cy); IqMid(p, &px, &py);
            int dx = (int)floor(px - cx + 0.5), dy = (int)floor(py - cy + 0.5);
            c.p[0] += dx; c.p[2] += dx; c.p[1] += dy; c.p[3] += dy;
        }
        return;
    }
    c.p[0] = p.a[0]; c.p[1] = p.a[1];
    auto near_ = [&](int i, bool angle) {
        float a = AsF(c.a[i]), b = AsF(p.a[i]);
        if (angle) { while (b - a > 3.14159265f) b -= 6.2831853f; while (a - b > 3.14159265f) b += 6.2831853f; if (fabsf(a - b) < 1.0f) c.p[i] = AsI(b); }
        else if (c.src == p.src && a * b > 0 && fabsf(a - b) <= fabsf(a) / 2) c.p[i] = AsI(b);
    };
    if (op == OP_ROTA) { near_(2, false); near_(3, true); }
    if (op == OP_ROTA3) { near_(4, false); near_(5, false); near_(6, true); }
}
static float IqCreep() { return g_iqAt.zoom != 1 ? (float)(3 * g_uw.scale) : 2.0f; }       // while the camera zooms, things that stand still move a little on the screen
static bool IqStood(const IqOp& p) { return p.known && (g_iqAt.zoom != 1 ? std::max(fabsf(p.vx), fabsf(p.vy)) : fabsf(p.vx) + fabsf(p.vy)) <= IqCreep(); }
static bool IqTurns(const IqOp& o) { const int op = kEntries[o.e].op; return op == OP_ROTA || op == OP_ROTA3; }
static void IqPairGroup(std::vector<int>& cur, std::vector<int>& old, bool calm) {     // calm: nearly all of this kind stand still
    const double limit = 120 * g_uw.scale, gap = limit / 2;
    static std::vector<float> cost;
    static std::vector<uint8_t> step;
    static std::vector<float> sizeC, sizeP, turnC, turnP;
    const int n = (int)cur.size(), m = (int)old.size();
    sizeC.resize(n); sizeP.resize(m); turnC.resize(n); turnP.resize(m);
    for (int i = 0; i < n; i++) { sizeC[i] = IqSize(g_iq[cur[i]]); turnC[i] = IqAngle(g_iq[cur[i]]); }
    for (int j = 0; j < m; j++) { sizeP[j] = IqSize(g_iqOld[old[j]]); turnP[j] = IqAngle(g_iqOld[old[j]]); }
    auto place = [&](const IqOp& o, double* x, double* y) { IqMid(o, x, y); if (o.ph == PH_WORLD) { *x -= o.ox; *y -= o.oy; } };
    auto dist = [&](int i, int j) {
        const IqOp &c = g_iq[cur[i]], &p = g_iqOld[old[j]];
        double cx, cy, px, py;
        place(c, &cx, &cy); place(p, &px, &py);
        double d = fabs(cx - px) + fabs(cy - py);
        if (d > limit || calm && d > 12 * g_uw.scale && (!p.known || IqStood(p))) return 1e9;
        d = fabs(cx - px - p.vx) + fabs(cy - py - p.vy);        // bullets fly on as they did: the one expected here, not just the nearest
        if (c.text >= 0 && g_iqText[c.text] != g_iqTextOld[p.text]) return 1e9;
        const float a = sizeC[i], b = sizeP[j];                 // pictures inside each other at one place differ only in this (background 108)
        if (a != b) d += 40 * g_uw.scale * fabsf(a - b) / std::max(a, b);
        if (turnC[i] != turnP[j]) d += 20 * g_uw.scale * IqTurn(turnC[i], turnP[j]);     // pieces of two beams that cross
        return d + (c.src != p.src ? 6 * g_uw.scale : 0);
    };
    // Very many alike: only partners at nearly the same place of the list (a band around the diagonal), so time and memory stay bounded.
    const int longer = std::max(n, m) + 1;
    const bool full = (LONGLONG)n * m <= 40000;
    const int band = full ? longer : std::max({ 40000 / longer, 16, m / n + 1 }), W = full ? m + 1 : 3 * band + 4;     // at least one step of the diagonal wide: every row reaches the next
    auto mid = [&](int i) { return (int)((LONGLONG)i * m / n); };
    auto lo = [&](int i) { return std::max(0, mid(i) - band); };
    auto hi = [&](int i) { return std::min(m, mid(i) + band); };
    auto cell = [&](int i, int j) { return (ptrdiff_t)i * W + (full ? j : j - (mid(i) - band - 1)); };
    if (cost.size() < (size_t)(n + 1) * W) { cost.resize((size_t)(n + 1) * W); step.resize((size_t)(n + 1) * W); }
    for (int i = 0; i <= n; i++) {                              // the cells next to the band count as unreachable
        if (lo(i) > 0) cost[cell(i, lo(i) - 1)] = 2e18f;
        for (int j = hi(i) + 1, up = hi(std::min(i + 1, n)); j <= up; j++) cost[cell(i, j)] = 2e18f;
    }
    for (int i = 0; i <= n; i++) {
        const ptrdiff_t row = cell(i, 0), above = i ? cell(i - 1, 0) : 0;
        for (int j = lo(i), end = hi(i); j <= end; j++) {
            double best = 1e18; uint8_t s = 0;
            if (!i && !j) best = 0;
            if (i && j) { double d = dist(i - 1, j - 1); if (d < 1e8 && cost[above + j - 1] + d < best) { best = cost[above + j - 1] + d; s = 1; } }
            if (i && cost[above + j] + gap < best) { best = cost[above + j] + gap; s = 2; }
            if (j && cost[row + j - 1] + gap < best) { best = cost[row + j - 1] + gap; s = 3; }
            cost[row + j] = (float)best; step[row + j] = s;
        }
    }
    for (int i = n, j = m; i || j;) {
        const uint8_t s = step[cell(i, j)];
        if (s == 1) {
            i--; j--;
            IqOp& c = g_iq[cur[i]]; const IqOp& p = g_iqOld[old[j]];
            double cx, cy, px, py;
            place(c, &cx, &cy); place(p, &px, &py);
            c.vx = (float)(cx - px); c.vy = (float)(cy - py);
            IqLink(c, p); g_iqStat.pairs++;
        } else if (s == 2) i--;
        else if (s == 3) j--;
        else break;
    }
}
static uint64_t IqPlaceKey(const IqOp& o) {
    double x, y; IqMid(o, &x, &y);
    int ix = (int)floor(x * 2) - (o.ph == PH_WORLD ? 2 * o.ox : 0), iy = (int)floor(y * 2) - (o.ph == PH_WORLD ? 2 * o.oy : 0);
    return ((uint64_t)Mix(Mix(o.key, o.src), ix) << 32) | Mix(Mix(0x55, iy), o.key);
}
static void IqPair() {
    struct Ref { uint64_t k; int i; };
    static std::vector<Ref> a, b;
    static std::vector<uint8_t> used;
    a.clear(); b.clear();
    for (int i = 0; i < (int)g_iq.size(); i++) if (kEntries[g_iq[i].e].op >= 0) a.push_back({ IqPlaceKey(g_iq[i]), i });
    for (int i = 0; i < (int)g_iqOld.size(); i++) if (kEntries[g_iqOld[i].e].op >= 0) b.push_back({ IqPlaceKey(g_iqOld[i]), i });
    auto less = [](const Ref& p, const Ref& q) { return p.k != q.k ? p.k < q.k : p.i < q.i; };
    std::sort(a.begin(), a.end(), less); std::sort(b.begin(), b.end(), less);
    used.assign(g_iqOld.size(), 0);
    for (size_t i = 0, j = 0; i < a.size() && j < b.size();) {  // 1. the same picture at the same place of the room: tiles, things standing still
        if (a[i].k < b[j].k) i++; else if (b[j].k < a[i].k) j++;
        else {
            size_t ie = i + 1, je = j + 1;
            while (ie < a.size() && a[ie].k == a[i].k) ie++;
            while (je < b.size() && b[je].k == b[j].k) je++;
            bool own = ie - i == je - j;
            if (ie - i > 1) for (size_t q = 0; own && q < ie - i; q++) own = IqSize(g_iq[a[i + q].i]) == IqSize(g_iqOld[b[j + q].i]);
            if (!own) {                                         // several at one place, one came or went, or they grow
                const float size = IqSize(g_iq[a[i].i]);
                bool same = true;
                for (size_t q = i; same && q < ie; q++) same = IqSize(g_iq[a[q].i]) == size;
                for (size_t q = j; same && q < je; q++) same = IqSize(g_iqOld[b[q].i]) == size;
                // All alike (a beam is laid anew every few ticks, for one tick the old and the new pieces lie on each other): they stand still.
                // Of different size, one inside the other: decided in step 2.
                for (size_t at = j; same && i < ie; i++) {
                    IqOp& c = g_iq[a[i].i];
                    for (size_t n = 0, most = std::min<size_t>(je - j, 64); n < most; n++) {
                        const size_t q = j + (at - j + n) % (je - j);
                        const IqOp& p = g_iqOld[b[q].i];
                        if (!IqStood(p) || IqTurn(IqAngle(c), IqAngle(p)) > 0.02f || c.text >= 0 && g_iqText[c.text] != g_iqTextOld[p.text]) continue;
                        IqLink(c, p); used[b[q].i] = 1; g_iqStat.still++; at = q + 1;
                        break;
                    }
                }
                i = ie; j = je; continue;
            }
            for (; i < ie; i++, j++) {
            IqOp& c = g_iq[a[i].i]; const IqOp& p = g_iqOld[b[j].i];
            const bool flying = fabsf(p.vx) + fabsf(p.vy) > 2;  // a bullet now where another one was: decided in step 2
            if (!flying && (c.text < 0 || g_iqText[c.text] == g_iqTextOld[p.text])) { IqLink(c, p); used[b[j].i] = 1; g_iqStat.still++; }
            }
        }
    }
    // 1b. nearly there (while the camera zooms the pieces of a beam laid anew lie a pixel beside the old ones): the same size and angle, and that
    // one stood still. It may be the partner of two: old and new pieces lie on each other for a tick.
    auto cellKey = [](const IqOp& o, int cx, int cy) { return ((uint64_t)Mix(o.key, (uint32_t)cx) << 32) | Mix(Mix(0x1b, (uint32_t)cy), o.key); };
    auto spot = [](const IqOp& o, int* x, int* y) { *x = o.a[0] - (o.ph == PH_WORLD ? o.ox : 0); *y = o.a[1] - (o.ph == PH_WORLD ? o.oy : 0); };
    // Only for kinds of which most stood still; in a cloud of flying bullets there is always one that lies nearly there.
    static std::vector<uint64_t> calm;                          // sorted keys
    calm.clear(); b.clear();
    for (int i = 0; i < (int)g_iqOld.size(); i++) if (IqTurns(g_iqOld[i])) b.push_back({ g_iqOld[i].key, i });
    std::sort(b.begin(), b.end(), less);
    for (size_t i = 0; i < b.size();) {
        size_t e = i, stood = 0, known = 0;
        for (; e < b.size() && b[e].k == b[i].k; e++) { stood += IqStood(g_iqOld[b[e].i]); known += g_iqOld[b[e].i].known; }
        if (known >= 8 && stood * 10 >= known * 6) calm.push_back(b[i].k);
        i = e;
    }
    auto isCalm = [&](uint32_t key) { return std::binary_search(calm.begin(), calm.end(), (uint64_t)key); };
    const int close = std::max(2, (int)(IqCreep() + 0.5f));
    a.clear(); b.clear();
    for (int i = 0; i < (int)g_iq.size(); i++) if (IqTurns(g_iq[i]) && !g_iq[i].paired && isCalm(g_iq[i].key)) a.push_back({ 0, i });
    if (!a.empty()) for (int i = 0; i < (int)g_iqOld.size(); i++) {
        const IqOp& p = g_iqOld[i];
        if (!IqTurns(p) || !IqStood(p) || !isCalm(p.key)) continue;
        int x, y; spot(p, &x, &y);
        b.push_back({ cellKey(p, x >> 3, y >> 3), i });
    }
    std::sort(b.begin(), b.end(), less);
    for (const Ref& w : a) {
        IqOp& c = g_iq[w.i];
        int x, y, best = -1, bestD = close + 1; spot(c, &x, &y);
        for (int cy = (y - close) >> 3; cy <= (y + close) >> 3; cy++) for (int cx = (x - close) >> 3; cx <= (x + close) >> 3; cx++) {
            const uint64_t k = cellKey(c, cx, cy);
            int tries = 64;
            for (auto it = std::lower_bound(b.begin(), b.end(), Ref{ k, 0 }, less); it != b.end() && it->k == k && tries--; ++it) {
                const IqOp& p = g_iqOld[it->i];
                int px, py; spot(p, &px, &py);
                const int d = std::max(abs(x - px), abs(y - py));
                if (d >= bestD || fabsf(IqSize(c) - IqSize(p)) > 0.03f * IqSize(p) || IqTurn(IqAngle(c), IqAngle(p)) > 0.02f || c.text >= 0 && g_iqText[c.text] != g_iqTextOld[p.text]) continue;
                bestD = d; best = it->i;
            }
        }
        if (best < 0) continue;
        IqLink(c, g_iqOld[best]); used[best] = 1; g_iqStat.still++;
    }
    a.clear(); b.clear();                                       // 2. the rest: per kind of picture, in the order they were drawn
    for (int i = 0; i < (int)g_iq.size(); i++) if (kEntries[g_iq[i].e].op >= 0 && !g_iq[i].paired) a.push_back({ g_iq[i].key, i });
    for (int i = 0; i < (int)g_iqOld.size(); i++) if (kEntries[g_iqOld[i].e].op >= 0 && !used[i]) b.push_back({ g_iqOld[i].key, i });
    std::sort(a.begin(), a.end(), less); std::sort(b.begin(), b.end(), less);
    static std::vector<int> cur, old;
    static std::vector<double> dx, dy;
    for (size_t i = 0, j = 0; i < a.size();) {
        uint64_t k = a[i].k;
        cur.clear(); old.clear();
        for (; i < a.size() && a[i].k == k; i++) cur.push_back(a[i].i);
        while (j < b.size() && b[j].k < k) j++;
        for (; j < b.size() && b[j].k == k; j++) old.push_back(b[j].i);
        if (!old.empty()) IqPairGroup(cur, old, isCalm((uint32_t)k));
        dx.clear(); dy.clear();
        bool median = false;
        for (int c : cur) {                                     // 3. new ones move like the room, in a background like their neighbours
            IqOp& o = g_iq[c];
            if (o.paired) continue;
            g_iqStat.lone++;
            if (IqWide(o) || o.ph != PH_WORLD && o.ph != PH_BG) continue;
            int mx = 0, my = 0;
            if (o.ph == PH_WORLD) { if (g_iqAt.zoom != 1) continue; mx = o.ox - g_iqAtOld.camx; my = o.oy - g_iqAtOld.camy; }
            else {
                if (!median) {
                    median = true;
                    for (int q : cur) if (g_iq[q].paired) { double x0, y0, x1, y1; IqOp w = g_iq[q]; IqMid(w, &x1, &y1); memcpy(w.a, w.p, sizeof w.a); IqMid(w, &x0, &y0); dx.push_back(x1 - x0); dy.push_back(y1 - y0); }
                    std::sort(dx.begin(), dx.end()); std::sort(dy.begin(), dy.end());
                }
                if (dx.empty()) continue;
                mx = (int)floor(dx[dx.size() / 2] + 0.5); my = (int)floor(dy[dy.size() / 2] + 0.5);
            }
            if (!mx && !my) continue;
            memcpy(o.p, o.a, sizeof o.p);
            int op = kEntries[o.e].op;
            o.p[0] -= mx; o.p[1] -= my;
            if (op == OP_EXTEND || op == OP_LINE || op == OP_BOX) { o.p[2] -= mx; o.p[3] -= my; }
            o.shift = true;
        }
    }
}

// ---- the tick
static void IqClear() {                                         // as the main loop does before each frame
    int s[3] = { G<int>(0xc965b0), G<int>(0xc965b4), G<int>(0xc965b8) };
    typedef int(__cdecl* F3)(int, int, int); typedef int(__cdecl* F1)(void*);
    g_iqPlay = true;
    ((F3)VA(0x773760))(g_iqAt.bg[0], g_iqAt.bg[1], g_iqAt.bg[2]);
    ((F1)VA(0x761b60))(nullptr);
    ((F3)VA(0x773760))(s[0], s[1], s[2]);
    g_iqPlay = false;
}
static void IqFlip() { g_iqPlay = true; IqCall(E_FLIP, nullptr); g_iqPlay = false; LONGLONG n = Now(); static LONGLONG last = 0; if (last) g_iqStat.worst = std::max(g_iqStat.worst, IqMs(n - last)); last = n; g_iqStat.flips++; }
// A graphics card that cannot draw 120 pictures makes the flip wait, and with it the game: a third of 120 ticks too long = one picture per tick
// for a while (10 s, then twice as long each time, at most 5 minutes).
struct IqGuard {
    int n = 0, slow = 0, pause = 0, length = 600;
    bool Tick(double ms) {                                      // true: a pause starts now
        if (pause > 0) { pause--; n = slow = 0; return false; }
        n++; slow += ms > 17.6;
        if (n < 120) return false;
        bool stop = slow >= 40;
        if (!slow) length = std::max(length / 2, 600);
        if (stop) { pause = length; length = std::min(length * 2, 18000); }
        n = slow = 0;
        return stop;
    }
};
static IqGuard g_iqGuard;
static bool IqWanted() {                                        // looked at once, at the first picture; the game chooses its own timing at the start too
    static int on = -1;
    if (on >= 0) return on != 0;
    DEVMODEW dm = {}; dm.dmSize = sizeof dm;
    const int hz = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) ? (int)dm.dmDisplayFrequency : 0;
    const char* why = G<uint8_t>(0x17f2f8f) ? "launch option -nofpslimit" : !G<int>(0x14736cc) ? "the game waits for a 60 Hz screen" : hz > 1 && hz < 100 ? "the screen is slower than 100 Hz" : nullptr;
    on = !why;
    LogLine("120 pictures per second: %s%s (screen %d Hz)", why ? "off, " : "on", why ? why : "", hz);
    return on != 0;
}
static void IqBegin() {
    g_iqReady = false;
    if (!g_iqMode || !IqWanted()) { g_iqOld.clear(); g_iqTextOld.clear(); return; }
    g_iqThread = GetCurrentThreadId();
    const LONGLONG t0 = Now();
    if (g_iqMode == 2 && g_iqGuard.Tick(IqMs(t0 - g_iqT0))) {
        static int said = 0;
        if (said++ < 5) LogLine("120 pictures per second are too much here: 60 for the next %d s", g_iqGuard.pause / 60);
    }
    g_iqT0 = t0;
    g_iqAtOld = g_iqAt;
    g_iqAt.pen = GetState();
    for (int i = 0; i < 4; i++) g_iqAt.area[i] = G<int>(0xc96880 + 4 * i);
    for (int i = 0; i < 3; i++) g_iqAt.bg[i] = G<int>(0xc965b0 + 4 * i);
    g_iq.clear(); g_iqText.clear();
    g_iqDirect = g_iqVerify > 0;
    g_iqRec = true;
}
static void IqEnd() {
    if (!g_iqRec) return;
    g_iqRec = false; g_iqReady = true;
}
static int g_iqShotN = 0;
static void IqShot(char what) {                                 // [Debug] "iqs n": halfway picture (h) and full picture (c) of n ticks in a row
    typedef int(__cdecl* F9)(int, int, int, int, const char*, int, int, int, int);
    char dir[MAX_PATH], path[MAX_PATH + 40];
    WideCharToMultiByte(CP_ACP, 0, g_gameDir, -1, dir, MAX_PATH, nullptr, nullptr);
    sprintf_s(path, "%siqs_%03d_%c.bmp", dir, g_iqShotN, what);
    g_iqPlay = true; ((F9)g_iqTramp[E_SAVE])(0, 0, g_uw.wide, g_uw.h, path, 0, 80, 1, -1); g_iqPlay = false;
    if (what == 'h') {                                          // the biggest world pictures of this tick and where they stand halfway
        LogLine("[iqd] tick %d camera %d -> %d", g_iqShotN, g_iqAtOld.camx, g_iqAt.camx);
        for (const IqOp& o : g_iq) if (kEntries[o.e].op >= 0 && o.ph <= PH_BG && o.sheet >= 0)
            LogLine("[iqd] %d e%d ph%d %06X by %06X sheet %d src %08X %s a %d %d %d %d p %d %d %d %d", g_iqShotN, o.e, o.ph, o.ra, o.by, o.sheet, o.src, o.paired ? "pair" : o.shift ? "shift" : "none", o.a[0], o.a[1], o.a[2], o.a[3], o.p[0], o.p[1], o.p[2], o.p[3]);
    }
    if (what == 'c') { g_iqShotN++; if (!--g_iqShots) g_iqShotN++; }      // a hole in the numbers: iqstray.py compares only ticks in a row
}
static void IqVerify() {                                        // the screen holds the game's own picture now
    typedef int(__cdecl* F9)(int, int, int, int, const char*, int, int, int, int);
    char dir[MAX_PATH], path[MAX_PATH + 40];
    WideCharToMultiByte(CP_ACP, 0, g_gameDir, -1, dir, MAX_PATH, nullptr, nullptr);
    for (int k = 0; k < 2; k++) {
        if (k) { IqClear(); IqPlay(1); }
        sprintf_s(path, "%siq_%d_%c.bmp", dir, g_iqVerified, k ? 'b' : 'a');
        g_iqPlay = true;
        int r = ((F9)g_iqTramp[E_SAVE])(0, 0, g_uw.wide, g_uw.h, path, 0, 80, 1, -1);
        g_iqPlay = false;
        LogLine("[iq] picture %d%c: %d, %d calls", g_iqVerified, k ? 'b' : 'a', r, (int)g_iq.size());
    }
    g_iqVerified++; g_iqVerify--;
}
static void IqPresent() {
    g_iqReady = false;
    const double tick = 1000.0 / 60, half = tick / 2;
    static double lead = 3;
    g_iqStat.ticks++; g_iqStat.calls += (int)g_iq.size();
    g_iqAt.camx = (int)floor(G<int>(G_CAMX) * g_uw.scale + 0.5) + g_uw.shift; g_iqAt.camy = (int)floor(G<int>(G_CAMY) * g_uw.scale + 0.5);
    g_iqAt.state = G<int>(0xc849fc); g_iqAt.area_ = G<int>(0x1b23d6c); g_iqAt.world = g_worldFrame; g_iqAt.zoom = G<float>(G_ZOOM);
    for (IqOp& o : g_iq) { o.ox = g_iqAt.camx; o.oy = g_iqAt.camy; }        // one camera per tick
    if (g_iqDirect) { IqVerify(); IqFlip(); }
    else if (g_iqMode == 1 || g_iqGuard.pause > 0) { IqPlay(1); IqFlip(); }
    else {
        const int far_ = (int)(100 * g_uw.scale);
        bool ok = !g_iqOld.empty() && g_iqAt.state == g_iqAtOld.state && g_iqAt.area_ == g_iqAtOld.area_ && g_iqAt.world == g_iqAtOld.world;
        if (ok && g_iqAt.world && (abs(g_iqAt.camx - g_iqAtOld.camx) > far_ || abs(g_iqAt.camy - g_iqAtOld.camy) > far_)) ok = false;
        if (!ok) g_iqStat.cut++;
        LONGLONG t1 = Now();
        if (ok) IqPair();
        LONGLONG t2 = Now();
        if (IqMs(t2 - g_iqT0) > 10) g_iqStat.late++;            // too slow for two pictures
        else {
            IqPlay(ok ? 0.5 : 1);
            if (g_iqShots > 0) IqShot('h');
            double need = IqMs(Now() - g_iqT0) + 0.3;
            lead = need > lead ? std::min(need, 6.0) : lead + (need - lead) * 0.02;
            LONGLONG slot = g_iqT0 + IqTicks(lead);
            IqWait(slot);
            IqFlip();
            g_iqStat.pair += IqMs(t2 - t1); g_iqStat.play += IqMs(Now() - t2); g_iqStat.first += need;
            IqClear();
            IqPlay(1);
            if (g_iqShots > 0) IqShot('c');
            IqWait(slot + IqTicks(half));
        }
        if (IqMs(t2 - g_iqT0) > 10) IqPlay(1);
        IqFlip();
    }
    IqFreeAll();
    std::swap(g_iq, g_iqOld); std::swap(g_iqText, g_iqTextOld);
    for (IqOp& o : g_iqOld) o.paired = o.shift = false;
    if (g_cfg.debug) {
        LONGLONG n = Now();
        if (!g_iqStat.t) g_iqStat.t = n;
        double s = IqMs(n - g_iqStat.t) / 1000;
        if (s >= 5) {
            auto& q = g_iqStat; double k = std::max(1, q.ticks);
            LogLine("[iq] ticks/s %.2f pictures/s %.1f worst %.1f ms; per tick: %.0f calls, %.0f still, %.0f moved, %.0f new; pairing %.2f ms, first picture after %.2f ms; direct %d cut %d late %d", q.ticks / s, q.flips / s, q.worst,
                q.calls / k, q.still / k, q.pairs / k, q.lone / k, q.pair / k, q.first / k, q.direct, q.cut, q.late);
            q = {}; q.t = n;
        }
    }
}

static int __cdecl IqEntry(int e, int* a, uint8_t* ret) {       // 1 = the DxLib function does not run now
    if (g_iqPlay) return 0;
    const Entry& en = kEntries[e];
    const uint32_t ra = (uint32_t)(ret - g_base) + 0x400000;
    if (ra >= 0x761000 && ra < 0x8f0000 && en.op != OP_STREXT) return 0;    // DxLib calling itself (loading a picture...); the text functions end in OP_STREXT
    if (en.kind == IQ_FLIP && !g_iqRec) { if (!g_iqReady) return 0; IqPresent(); return 1; }
    if (!g_iqRec || GetCurrentThreadId() != g_iqThread) return 0;
    if (en.kind == IQ_FLIP || en.kind == IQ_FLUSH) { IqFlush(); return 0; }
    if (en.kind == IQ_FREE) {                                   // the list still needs it
        int w = 0, h = 0;
        o_GetSize(a[0], &w, &h);
        if (g_iqFreePx + (LONGLONG)w * h > 32 << 20) { IqFlush(); return 0; }   // a room exchanges its sheets: not all old and new ones in memory at once
        g_iqFreePx += (LONGLONG)w * h;
        g_iqFree.push_back(a[0]);
        return 1;
    }
    IqOp o = {};
    o.e = e; o.text = -1;
    memcpy(o.a, a, en.args * 4);
    if (en.op >= 0) {
        bool sprite = ra >= 0x407810 && ra < 0x408aa0;
        o.key = Mix(Mix(e, sprite || !g_iqKey ? ra : 1), g_iqKey);
        o.ph = CurPhase(); o.ra = ra; o.sheet = sprite ? G<int16_t>(G_SHEET) : -1; o.by = sprite && g_iqShots > 0 ? DrawnBy(a) : 0;
        if (sprite) {
            o.key = Mix(Mix(o.key, G<int16_t>(G_SHEET)), DrawnBy(a));
            o.src = Mix(Mix(Mix(Mix(1, G<int16_t>(G_SRCX)), G<int16_t>(G_SRCY)), G<int16_t>(G_SRCW)), G<int16_t>(G_SRCH));
        }
        o.key = Mix(o.key, o.ph);
        if (en.op == OP_STREXT) { o.text = (int)g_iqText.size(); g_iqText.push_back(a[2] ? (const char*)a[2] : ""); }
    }
    g_iq.push_back(o);
    if (en.kind != IQ_DRAW || g_iqDirect) { g_iqPlay = true; IqCall(e, a); g_iqPlay = false; }      // run here: what the function calls itself is not recorded
    return 1;
}
// The answer goes into the saved eax (free at the start of a cdecl function), not into a global: DxLib has threads of its own.
#define IQ_THUNK(name, n) static __declspec(naked) void name() { SAVE_REGS __asm lea eax, [esp + 168] __asm push dword ptr [esp + 164] __asm push eax __asm push n \
    __asm call IqEntry __asm add esp, 12 __asm mov [esp + 160], eax LOAD_REGS __asm test eax, eax __asm jne skip_ __asm jmp dword ptr [g_iqTramp + n * 4] __asm skip_: __asm xor eax, eax __asm ret }
IQ_THUNK(Q0, 0) IQ_THUNK(Q1, 1) IQ_THUNK(Q2, 2) IQ_THUNK(Q3, 3) IQ_THUNK(Q4, 4) IQ_THUNK(Q5, 5) IQ_THUNK(Q6, 6) IQ_THUNK(Q7, 7) IQ_THUNK(Q8, 8) IQ_THUNK(Q9, 9)
IQ_THUNK(Q10, 10) IQ_THUNK(Q11, 11) IQ_THUNK(Q12, 12) IQ_THUNK(Q13, 13) IQ_THUNK(Q14, 14) IQ_THUNK(Q15, 15) IQ_THUNK(Q16, 16) IQ_THUNK(Q17, 17) IQ_THUNK(Q18, 18) IQ_THUNK(Q19, 19)
static void* const kIqThunks[E_COUNT] = { Q0, Q1, Q2, Q3, Q4, Q5, Q6, Q7, Q8, Q9, Q10, Q11, Q12, Q13, Q14, Q15, Q16, Q17, Q18, Q19 };

static bool IqInstall() {
    static const size_t known[E_COUNT] = { 6, 6, 9, 6, 5, 6, 7, 9, 9, 5, 6, 6, 6, 9, 2, 6, 2, 6, 6, 5 };
    for (int i = 0; i < E_COUNT; i++) if (memcmp(VA(kEntries[i].va), kEntries[i].start, known[i])) { LogLine("120 pictures per second: NOT active, %06X has other code; the rest of the mod works", kEntries[i].va); return false; }
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return false;
    for (int i = 0; i < E_COUNT; i++) {
        uint8_t* p = VA(kEntries[i].va); const int n = kEntries[i].len;
        memcpy(t, p, n); t[n] = 0xe9;
        int rel = (int)(p + n - (t + n + 5)); memcpy(t + n + 1, &rel, 4);
        g_iqTramp[i] = t; t += 32;
    }
    for (int i = 0; i < E_COUNT; i++) {
        uint8_t* p = VA(kEntries[i].va); const int n = kEntries[i].len;
        DWORD old, x;
        VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old);
        int rel = (int)((uint8_t*)kIqThunks[i] - (p + 5));
        p[0] = 0xe9; memcpy(p + 1, &rel, 4); memset(p + 5, 0x90, n - 5);
        VirtualProtect(p, n, old, &x);
    }
    FlushInstructionCache(GetCurrentProcess(), VA(0x761000), 0x60000);
    g_iqMode = 2;
    g_iq.reserve(8000); g_iqOld.reserve(8000);
    LogLine("SELFTEST 120 pictures per second: %d library functions hooked, 0 missing", (int)E_COUNT);
    return true;
}
