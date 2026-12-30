// ETW Unit Control - dinput8.dll proxy mod for Empire: Total War (Steam build 1.5.0.0, 2023).
//
// Feature: rotate in place.
//   Ctrl + right-drag     : one selected unit keeps its position (formation-line centre) and width and
//                           turns to face the direction the mouse moved. Several selected units turn as
//                           a group about the centre of the selection, keeping their formation.
//   Ctrl + Alt + left-drag: same thing. Plain Ctrl+left and Ctrl+Alt+left clicks reach the game unchanged.
//
// Feature: move by dragging (Attila style).
//   Alt + left-drag on a unit: the unit (or the whole selection, if the grabbed unit is selected) follows the
//                           pointer, keeping facing and width; release to order it there. Holding Ctrl
//                           during the drag freezes the position and turns the units about their centre.
//
// Campaign fixes: the crash after a lost election without minister candidates, and AI turns that get slower and
// slower in long sessions.
//

#define DIRECTINPUT_VERSION 0x0800
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <dinput.h>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <share.h>

typedef unsigned int u32;

// ---------------------------------------------------------------- logging
static CRITICAL_SECTION g_logLock;
static FILE* g_log = nullptr;

static void Log(const char* fmt, ...)
{
    EnterCriticalSection(&g_logLock);
    if (g_log) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
        fputc('\n', g_log);
        fflush(g_log);
    }
    LeaveCriticalSection(&g_logLock);
}

static void OpenLog(HMODULE self)
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(self, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"etw_unitcontrol.log");
    g_log = _wfsopen(path, L"w", _SH_DENYWR);
}

// ---------------------------------------------------------------- real dinput8
typedef HRESULT(WINAPI* DirectInput8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
static HMODULE g_realDll = nullptr;
static DirectInput8Create_t g_realCreate = nullptr;

static bool LoadRealDll()
{
    if (g_realDll) return true;
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);           // SysWOW64 for a 32-bit process
    wcscat_s(path, L"\\dinput8.dll");
    g_realDll = LoadLibraryW(path);
    if (!g_realDll) { Log("ERROR: could not load real dinput8.dll"); return false; }
    g_realCreate = (DirectInput8Create_t)GetProcAddress(g_realDll, "DirectInput8Create");
    return g_realCreate != nullptr;
}

// ---------------------------------------------------------------- safe memory helpers
static bool ReadU32(u32 addr, u32& v)
{
    __try { v = *(volatile u32*)addr; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool ReadF(u32 addr, float& v)
{
    __try { v = *(volatile float*)addr; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// ---------------------------------------------------------------- game addresses (Empire.exe 1.5.0.0)
// The addresses below are for an Empire.exe loaded at 0x400000, its preferred address. The Steam exe allows Windows to
// load it elsewhere (ASLR), and then everything in it moves by the same distance.
static const u32 EXE_BASE = (u32)GetModuleHandleW(nullptr);
static u32 At(u32 address) { return address - 0x00400000 + EXE_BASE; }
static const u32 LINE_SITE = At(0x0064515F), LINE_FN = At(0x005D43A0);
static const u32 CMD_SITE1 = At(0x00614007), CMD_SITE2 = At(0x00614072), CMD_FN = At(0x00580320);
static const u32 CTL_DRAG = 0x31C;
static const u32 CTL_ALTMODE = 0x3B0;
static const u32 CTL_SEL = 0x3D4;
static const u32 UNIT_POS = 0x284;       // unit: formation-line centre x, y, z
static const u32 UNIT_WIDTH = 0x298;     // unit: formation width (m)
static const u32 UNIT_ANGLE = 0x29C;      // unit: ordered direction, 65536 = full turn: line direction = (cos, -sin)
static const u32 UNIT_ORDERS = 0x304, ORDER_SIZE = 0x8C, ORDER_SLOTS = 10;   // unit: ring of orders; +8 in a slot: its type
static const u32 UNIT_ORDER_COUNT = 0x87C, UNIT_ORDER_FIRST = 0x880;         // orders not yet done, slot of the current one
static const u32 ORDER_FORM_LINE = At(0x012156A0);                               // type: march to a line and form up on it
static const u32 UNIT_FORM = 0xA28;      // unit: -> formation object (shared by the unit's soldiers)
static const u32 FORM_RIGHT = 0x654;     // formation object: line direction x, z (facing = (-z, x))
static const u32 FORM_CENTRE = 0x634, FORM_SIZE = 0x64C;   // formation object: where the men are now: centre x, z; width, depth
static const u32 EXEC_SITE = At(0x006086BE), EXEC_FN = At(0x00605F30);
static const u32 PREV_SITE = At(0x0064518B), PREV_FN = At(0x0058F350);
static const u32 PREV_VALID = At(0x00605D40), PREV_PUSH = At(0x004559D0);
static const u32 PREV_DTOR1 = At(0x005AA910), PREV_DTOR2 = At(0x005AA960);
static const u32 GAME_ALLOC = At(0x00FF6630), GAME_FREE = At(0x01167823);
static const u32 ANGLE_FN = At(0x005D4780);
static const u32 CMD_HANDLER = 4;
static const u32 HOVER_SITE = At(0x00641FBF), HOVER_FN = At(0x00648980);
static const u32 KBD_SITE = At(0x0047A670), KBD_FN = At(0x00D537F0);   // per frame: keyboard poll (DirectInput GetDeviceState)
static const u32 KBD_STATE = At(0x014C3730), KBD_PREV = At(0x014C3830); // 256-byte key state (DIK codes), previous frame's copy
static const u32 DRAGKIND_SITE = At(0x00645045), DRAGKIND_FN = At(0x005D4570);  // drag kind: 0 = line drag, 5 = too short, 1-3 = target
static const u32 PREVOK_SITE = At(0x00645062), PREVOK_FN = At(0x00761370);      // (sel list)->can preview(cursor pick)
static const u32 CTL_HOVER = 0x504;
static const u32 INVIEW_SITE = At(0x005D469B), INVIEW_FN = At(0x01018430);      // is the drag's end point on screen?
static const u32 ELECT_SITE_A = At(0x0088DBA9), ELECT_SITE_B = At(0x0088DDCB), ELECT_SCORE_FN = At(0x008B04C0);

static bool PickRead(u32 pk, float& x, float& z)
{
    u32 g = 0, n = 0, arr = 0;
    if (!pk) return false;
    if (ReadU32(pk + 0x10, g) && g && ReadF(g, x) && ReadF(g + 8, z)) return true;
    if (ReadU32(pk + 8, n) && n && ReadU32(pk + 0xC, arr) && arr && ReadF(arr + 4, x) && ReadF(arr + 12, z)) return true;
    return false;
}
static void PickWrite(u32 pk, float x, float z)
{
    if (!pk) return;
    __try {
        u32 n = *(u32*)(pk + 8), arr = *(u32*)(pk + 0xC);
        for (u32 i = 0; arr && i < n && i < 64; ++i) { float* e = (float*)(arr + i * 0x1C); e[1] = x; e[3] = z; }
        float* g = *(float**)(pk + 0x10);
        if (g) { g[0] = x; g[2] = z; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---------------------------------------------------------------- unit geometry
// One selected unit: formation-line centre C, width W and line direction r (the unit's "right" vector;
// the unit faces r rotated by +90 degrees, i.e. (-r.z, r.x)).
// A unit marching to its ordered line: all of it is the ordered formation, not what the men look like on the way.
// (ax, az) is where the men are now, d the depth of the formation at width w.
struct UnitGeo { u32 unit; float cx, cz, w, rx, rz; bool hasDir; float ax, az, d; bool hasNow, marching; };
static const float MOVED_DIST = 4.0f;    // men further than this from their line: not standing on it
static const int MAX_UNITS = 64;

static bool IsMarching(u32 unit)
{
    u32 n = 0, first = 0, type = 0;
    return ReadU32(unit + UNIT_ORDER_COUNT, n) && n && n <= ORDER_SLOTS && ReadU32(unit + UNIT_ORDER_FIRST, first) &&
           first < ORDER_SLOTS && ReadU32(unit + UNIT_ORDERS + first * ORDER_SIZE + 8, type) && type == ORDER_FORM_LINE;
}

static bool ReadUnitGeo(u32 unit, UnitGeo& g)
{
    g = UnitGeo(); g.unit = unit;
    float y;
    if (!unit || !ReadF(unit + UNIT_POS, g.cx) || !ReadF(unit + UNIT_POS + 4, y) || !ReadF(unit + UNIT_POS + 8, g.cz) ||
        !ReadF(unit + UNIT_WIDTH, g.w)) return false;
    if (!(fabsf(g.cx) < 1e5f && fabsf(g.cz) < 1e5f)) return false;
    if (!(g.w > 1.0f && g.w < 500.0f)) g.w = 0;
    u32 form = 0; float rx, rz;
    if (ReadU32(unit + UNIT_FORM, form) && form && ReadF(form + FORM_RIGHT, rx) && ReadF(form + FORM_RIGHT + 4, rz)) {
        float l = sqrtf(rx * rx + rz * rz);
        if (l > 0.9f && l < 1.1f) {
            g.rx = rx / l; g.rz = rz / l; g.hasDir = true;
            u32 a = 0;                          // the direction above is the current one
            if (IsMarching(unit) && ReadU32(unit + UNIT_ANGLE, a)) {
                float t = (float)(short)(a & 0xFFFF) * (3.14159265f / 32768.0f);
                g.rx = cosf(t); g.rz = -sinf(t); g.marching = true;
            }
        }
        float aw, ad;
        if (g.w > 0 && ReadF(form + FORM_CENTRE, g.ax) && ReadF(form + FORM_CENTRE + 4, g.az) &&
            ReadF(form + FORM_SIZE, aw) && ReadF(form + FORM_SIZE + 4, ad) && fabsf(g.ax) < 1e5f && fabsf(g.az) < 1e5f &&
            aw > 0 && aw < 500.0f && ad > 0 && ad < 500.0f) {
            g.d = fminf(aw * ad / g.w, 100.0f);  // the same men on the ordered width
            g.hasNow = true;
            // not marching to a line but away from the last one (attacking, pushed back): the line is where the men are
            float lx = g.ax - g.rz * g.d * 0.5f, lz = g.az + g.rx * g.d * 0.5f;
            if (g.hasDir && !g.marching && (lx - g.cx) * (lx - g.cx) + (lz - g.cz) * (lz - g.cz) > MOVED_DIST * MOVED_DIST) { g.cx = lx; g.cz = lz; }
        }
    }
    return true;
}

// The rotated line of every unit, for a drag direction d (unit vector).
// One unit: the line is centred on the unit, at its width, along d.
// Several units: the whole group turns about its centre (mean of the unit centres) by the angle between
// the group's current line direction (mean of the units' directions) and d; each unit keeps its offset
// from the centre (rotated) and its own direction relative to the group.
struct Line { float x0, z0, x1, z1; };
static bool PlanLines(const UnitGeo* u, int n, float dx, float dz, float fallbackW, Line* out, float* gcx, float* gcz)
{
    if (n < 1) return false;
    float c = 1, s = 0, gx = 0, gz = 0;
    if (n == 1) {
        gx = u[0].cx; gz = u[0].cz;
        float w = u[0].w > 0 ? u[0].w : fallbackW, h = w * 0.5f;
        out[0] = { gx - dx * h, gz - dz * h, gx + dx * h, gz + dz * h };
    } else {
        float sx = 0, sz = 0;
        for (int i = 0; i < n; ++i) {
            if (!u[i].hasDir || u[i].w <= 0) return false;
            gx += u[i].cx; gz += u[i].cz; sx += u[i].rx; sz += u[i].rz;
        }
        gx /= n; gz /= n;
        float l = sqrtf(sx * sx + sz * sz);
        if (l < 1e-3f) { sx = u[0].rx; sz = u[0].rz; l = 1; }   // directions cancel out: use the first unit
        sx /= l; sz /= l;
        c = sx * dx + sz * dz;            // rotation taking the group direction onto d
        s = sx * dz - sz * dx;
        for (int i = 0; i < n; ++i) {
            float ox = u[i].cx - gx, oz = u[i].cz - gz;
            float cx = gx + ox * c - oz * s, cz = gz + ox * s + oz * c;
            float rx = u[i].rx * c - u[i].rz * s, rz = u[i].rx * s + u[i].rz * c;
            float h = u[i].w * 0.5f;
            out[i] = { cx - rx * h, cz - rz * h, cx + rx * h, cz + rz * h };
        }
    }
    if (gcx) *gcx = gx;
    if (gcz) *gcz = gz;
    return true;
}

// ---------------------------------------------------------------- rotate state (game main thread only)
struct RotState {
    bool active = false;        // a rotate-drag is in progress (or its order is still pending)
    bool released = false;      // button released, waiting for the order command
    DWORD releaseTick = 0;
    bool captured = false;      // selection read
    bool valid = false;         // selection usable for a rotation
    int n = 0;
    UnitGeo units[MAX_UNITS];
    u32 startPick = 0; bool haveStart = false; float sx = 0, sz = 0;   // real drag start
    float rx = 0, rz = 0; bool haveCur = false;                         // real current cursor point
    float wcx = 1e30f, wcz = 1e30f;                                     // last written cursor point
    u32 cmd = 0;                                                        // the order command created for this drag
    bool loggedPreview = false;
    bool havePlan = false;                                              // lines[] / groupLine valid for this frame
    Line lines[MAX_UNITS];                                              // per unit, same order as units[]
    Line groupLine;                                                     // what the drag picks hold
    // move mode (Alt+left-drag on a unit): the units follow the pointer; while Ctrl is held the position
    // is frozen and the mouse turns them about their centre instead
    int mode = 0;                                                       // MODE_ROTATE / MODE_MOVE
    u32 wantUnit = 0;                                                   // the grabbed unit (must be selected)
    bool moveInit = false, rotPhase = false;
    float bx = 0, bz = 0;                                               // translation base point (cursor)
    float offX = 0, offZ = 0;                                           // offset collected before the base point
    float pvx = 0, pvz = 0;                                             // rotation pivot point (cursor when Ctrl went down)
    bool haveRot = false; float rdx = 0, rdz = 0;                       // chosen line direction (rotation)
    bool wrotePicks = false;                                            // the drag picks hold our line this frame
    POINT lockPt = { 0, 0 }; bool haveLock = false;                     // rotation: cursor held here (screen)
    float vx = 0, vz = 0;                                               // turning: line direction when Ctrl went down
    float turn = 0;                                                     // turning: angle so far (radians, + = CCW)
};
static const float TURN_PER_PIXEL = 0.4f * 3.14159265f / 180.0f;   // 0.4 degrees per pixel of mouse movement
enum { MODE_ROTATE = 0, MODE_MOVE = 1 };
static RotState g_rot;
static u32 g_ctl = 0;           // battle UI controller (learned from the hover update and line-builder calls)
static const float MIN_DRAG = 1.5f;   // metres of drag before the rotation applies

static void RotBegin(const char* how, int mode = MODE_ROTATE, u32 wantUnit = 0)
{
    g_rot = RotState();
    g_rot.active = true;
    g_rot.mode = mode; g_rot.wantUnit = wantUnit;
    if (wantUnit) Log("move drag begin (%s), grabbed unit %08X", how, wantUnit);
    else Log("rotate drag begin (%s)", how);
}

static u32 HoverUnit()
{
    u32 t = 0, u = 0;
    if (!g_ctl || !ReadU32(g_ctl + CTL_HOVER + 8, t) || t != 1 || !ReadU32(g_ctl + CTL_HOVER + 0x10, u)) return 0;
    return u;
}
static bool InSelection(u32 unit)
{
    u32 sel = 0, cnt = 0, arr = 0, u = 0;
    if (!unit || !g_ctl || !ReadU32(g_ctl + CTL_SEL, sel) || !sel || !ReadU32(sel + 0x3C, cnt) || !ReadU32(sel + 0x40, arr) || !arr) return false;
    for (u32 i = 0; i < cnt && i < 512; ++i) if (ReadU32(arr + i * 4, u) && u == unit) return true;
    return false;
}

static void RotCapture(u32 ctl)
{
    if (g_rot.captured || !ctl) return;
    g_rot.captured = true;
    u32 sel = 0, cnt = 0, arr = 0;
    if (!ReadU32(ctl + CTL_SEL, sel) || !sel || !ReadU32(sel + 0x3C, cnt) || !ReadU32(sel + 0x40, arr) || !arr || !cnt) {
        Log("  no selection"); return;
    }
    if (cnt > (u32)MAX_UNITS) { Log("  %u units selected: too many, passing the drag through", cnt); return; }
    for (u32 i = 0; i < cnt; ++i) {
        u32 unit = 0;
        if (!ReadU32(arr + i * 4, unit) || !ReadUnitGeo(unit, g_rot.units[i])) { Log("  could not read unit %u", i); return; }
        UnitGeo& g = g_rot.units[i];
        Log("  unit %08X centre (%.2f, %.2f) width %.2f dir %s(%.3f, %.3f)%s", unit, g.cx, g.cz, g.w,
            g.hasDir ? "" : "unknown ", g.rx, g.rz, g.marching ? " [marching there]" : "");
        if ((cnt > 1 || g_rot.mode == MODE_MOVE) && (!g.hasDir || g.w <= 0)) { Log("  unit %u has no usable facing/width: passing the drag through", i); return; }
    }
    if (g_rot.mode == MODE_MOVE) {
        bool found = false;
        for (u32 i = 0; i < cnt; ++i) found |= g_rot.units[i].unit == g_rot.wantUnit;
        if (!found) { Log("  grabbed unit %08X is not selected: passing the drag through", g_rot.wantUnit); return; }
    }
    g_rot.n = (int)cnt; g_rot.valid = true;
}

// Track the real drag start and cursor points; the cursor pick is a fresh game value unless it still holds
// what we wrote last time.
static void RotTrack(u32 startPk, u32 curPk)
{
    float x, z;
    if (startPk && (!g_rot.haveStart || startPk != g_rot.startPick) && PickRead(startPk, x, z)) {
        g_rot.startPick = startPk; g_rot.sx = x; g_rot.sz = z; g_rot.haveStart = true;
    }
    if (curPk && PickRead(curPk, x, z) && (fabsf(x - g_rot.wcx) > 1e-3f || fabsf(z - g_rot.wcz) > 1e-3f)) {
        g_rot.rx = x; g_rot.rz = z; g_rot.haveCur = true;
    }
}

// The units face the way the mouse moved: facing f = drag direction, so the formation line runs along
// r = (f.z, -f.x) (the game's facing is the line direction turned by +90 degrees: f = (-r.z, r.x)).
// Returns the line direction r.
static bool RotDir(float& dx, float& dz, float& len)
{
    if (!g_rot.haveStart || !g_rot.haveCur) return false;
    float fx = g_rot.rx - g_rot.sx, fz = g_rot.rz - g_rot.sz;
    len = sqrtf(fx * fx + fz * fz);
    if (len < MIN_DRAG) return false;
    fx /= len; fz /= len;
    dx = fz; dz = -fx;
    return true;
}

// The grabbed unit may still be on its way to its ordered line. Then the ordered formation has to be brought to the
// pointer: put its block (which lies behind the line) where the men are now, and further to the pointer if that is
// outside the ordered block. The other units of a group keep their ordered places relative to it.
static void BringToPointer()
{
    for (int i = 0; i < g_rot.n; ++i) {
        const UnitGeo& u = g_rot.units[i];
        if (u.unit != g_rot.wantUnit || !u.marching || !u.hasNow) continue;
        float fx = -u.rz, fz = u.rx, h = u.d * 0.5f;            // facing, half depth
        float bx = u.cx - fx * h, bz = u.cz - fz * h;           // centre of the ordered block
        float dx = u.ax - bx, dz = u.az - bz;
        if (dx * dx + dz * dz < MOVED_DIST * MOVED_DIST) return;
        float px = g_rot.sx - u.ax, pz = g_rot.sz - u.az;       // grab point, seen from the centre
        float r = px * u.rx + pz * u.rz, f = px * fx + pz * fz, hw = u.w * 0.5f;
        float er = r - fminf(fmaxf(r, -hw), hw), ef = f - fminf(fmaxf(f, -h), h);
        g_rot.offX += dx + u.rx * er + fx * ef;
        g_rot.offZ += dz + u.rz * er + fz * ef;
        Log("  unit %08X is on the move: men at (%.2f, %.2f), ordered line at (%.2f, %.2f), brought to the pointer by (%.2f, %.2f)",
            u.unit, u.ax, u.az, u.cx, u.cz, g_rot.offX, g_rot.offZ);
        return;
    }
}

// Move mode, once per frame: the units follow the pointer (offset = cursor - grab point). While Ctrl is
// held the offset is frozen, the cursor is held in place and moving the mouse left/right turns the units
// counter-clockwise/clockwise; releasing Ctrl keeps that facing and the units follow the pointer again.
static void MoveUpdate()
{
    if (g_rot.mode != MODE_MOVE || !g_rot.haveStart || !g_rot.haveCur) return;
    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (!g_rot.moveInit) {
        g_rot.moveInit = true;
        g_rot.bx = g_rot.sx; g_rot.bz = g_rot.sz;
        BringToPointer();
    }
    if (ctrl && !g_rot.rotPhase) {
        g_rot.offX += g_rot.rx - g_rot.bx; g_rot.offZ += g_rot.rz - g_rot.bz;
        g_rot.rotPhase = true; g_rot.pvx = g_rot.rx; g_rot.pvz = g_rot.rz;
        g_rot.haveLock = GetCursorPos(&g_rot.lockPt) != FALSE;
        // the turn starts from the current direction: the last chosen one, else the group's own
        if (!g_rot.haveRot) {
            float sx = 0, sz = 0;
            for (int i = 0; i < g_rot.n; ++i) { sx += g_rot.units[i].rx; sz += g_rot.units[i].rz; }
            float l = sqrtf(sx * sx + sz * sz);
            if (l < 1e-3f && g_rot.n > 0) { sx = g_rot.units[0].rx; sz = g_rot.units[0].rz; l = 1; }
            if (l < 1e-3f) { sx = 1; sz = 0; l = 1; }
            g_rot.rdx = sx / l; g_rot.rdz = sz / l; g_rot.haveRot = true;
        }
        g_rot.vx = g_rot.rdx; g_rot.vz = g_rot.rdz; g_rot.turn = 0;   // base direction, turn angle
        Log("  ctrl down: position frozen at offset (%.2f, %.2f), turning; cursor held at (%ld, %ld)",
            g_rot.offX, g_rot.offZ, g_rot.lockPt.x, g_rot.lockPt.y);
    } else if (!ctrl && g_rot.rotPhase) {
        g_rot.rotPhase = false; g_rot.haveLock = false;
        // the cursor is back on the grab spot: continue the translation from the frozen position
        g_rot.bx = g_rot.pvx; g_rot.bz = g_rot.pvz;
        Log("  ctrl up: moving again");
    }
    if (g_rot.rotPhase) {
        // The cursor is held on the unit: each frame the horizontal mouse movement turns the units (left =
        // counter-clockwise, right = clockwise, seen from above) and the cursor is put back.
        POINT p;
        if (g_rot.haveLock && GetCursorPos(&p) && (p.x != g_rot.lockPt.x || p.y != g_rot.lockPt.y)) {
            g_rot.turn -= (float)(p.x - g_rot.lockPt.x) * TURN_PER_PIXEL;
            SetCursorPos(g_rot.lockPt.x, g_rot.lockPt.y);
        }
        // seen from above with x to the right and z up the screen, +angle is counter-clockwise
        float c = cosf(g_rot.turn), s = sinf(g_rot.turn);
        g_rot.rdx = g_rot.vx * c - g_rot.vz * s; g_rot.rdz = g_rot.vx * s + g_rot.vz * c;
    }
}

// The target line of every unit for the current drag state, the group centre and the group's line direction.
static bool ComputePlan(const UnitGeo* u, int n, Line* out, float& gx, float& gz, float& ldx, float& ldz)
{
    if (n < 1) return false;
    float ox = 0, oz = 0, dx = 0, dz = 0, fallbackW = 0;
    bool rot;
    if (g_rot.mode == MODE_ROTATE) {
        if (!RotDir(dx, dz, fallbackW)) return false;
        rot = true;
    } else {
        if (!g_rot.moveInit) return false;
        ox = g_rot.offX; oz = g_rot.offZ;
        if (!g_rot.rotPhase) { ox += g_rot.rx - g_rot.bx; oz += g_rot.rz - g_rot.bz; }
        rot = g_rot.haveRot; dx = g_rot.rdx; dz = g_rot.rdz;
    }
    if (rot) {
        if (!PlanLines(u, n, dx, dz, fallbackW, out, &gx, &gz)) return false;
    } else {                                   // keep every unit's facing and width
        float sx = 0, sz = 0; gx = gz = 0;
        for (int i = 0; i < n; ++i) {
            if (!u[i].hasDir || u[i].w <= 0) return false;
            float h = u[i].w * 0.5f;
            out[i] = { u[i].cx - u[i].rx * h, u[i].cz - u[i].rz * h, u[i].cx + u[i].rx * h, u[i].cz + u[i].rz * h };
            gx += u[i].cx; gz += u[i].cz; sx += u[i].rx; sz += u[i].rz;
        }
        gx /= n; gz /= n;
        float l = sqrtf(sx * sx + sz * sz);
        if (l < 1e-3f) { sx = u[0].rx; sz = u[0].rz; l = 1; }
        dx = sx / l; dz = sz / l;
    }
    for (int i = 0; i < n; ++i) { out[i].x0 += ox; out[i].x1 += ox; out[i].z0 += oz; out[i].z1 += oz; }
    gx += ox; gz += oz; ldx = dx; ldz = dz;
    return true;
}

// Preview: one unit gets its exact line; a group gets one line through the group centre along d that spans
// the rotated group (the game then lays the preview out along it).
static void RotPreview(u32 startPk, u32 curPk)
{
    if (!g_rot.active || !g_rot.valid || !startPk || !curPk) return;
    RotTrack(startPk, curPk);
    MoveUpdate();
    float dx, dz;
    Line lines[MAX_UNITS]; float gx, gz;
    if (!ComputePlan(g_rot.units, g_rot.n, lines, gx, gz, dx, dz)) return;
    Line L = lines[0];
    if (g_rot.n > 1) {
        float lo = 0, hi = 0;
        for (int i = 0; i < g_rot.n; ++i) {
            float a = (lines[i].x0 - gx) * dx + (lines[i].z0 - gz) * dz, b = (lines[i].x1 - gx) * dx + (lines[i].z1 - gz) * dz;
            lo = fminf(lo, fminf(a, b)); hi = fmaxf(hi, fmaxf(a, b));
        }
        L = { gx + dx * lo, gz + dz * lo, gx + dx * hi, gz + dz * hi };
    }
    PickWrite(startPk, L.x0, L.z0);
    PickWrite(curPk, L.x1, L.z1);
    g_rot.wcx = L.x1; g_rot.wcz = L.z1;
    g_rot.wrotePicks = true;
    memcpy(g_rot.lines, lines, sizeof(Line) * g_rot.n);
    g_rot.groupLine = L; g_rot.havePlan = true;
    if (!g_rot.loggedPreview) {
        g_rot.loggedPreview = true;
        Log("  preview: facing (%.3f, %.3f), %d unit(s), centre (%.2f, %.2f)", -dz, dx, g_rot.n, gx, gz);
    }
    if (g_rot.mode == MODE_MOVE) {             // log the move preview now and then
        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 500) { lastLog = GetTickCount(); Log("  move preview: centre (%.2f, %.2f) facing (%.3f, %.3f)%s", gx, gz, -dz, dx, g_rot.rotPhase ? " [rotating]" : ""); }
    }
}

static void RestorePicks(u32 startPk, u32 curPk)
{
    if (g_rot.haveStart) PickWrite(startPk, g_rot.sx, g_rot.sz);
    if (g_rot.haveCur) PickWrite(curPk, g_rot.rx, g_rot.rz);
    g_rot.wcx = g_rot.wcz = 1e30f;
}

static void RotTimeout()
{
    if (g_rot.active && g_rot.released && GetTickCount() - g_rot.releaseTick > 1500) {
        Log("rotate drag ended without an order");
        g_rot.active = false;
    }
}

// ---------------------------------------------------------------- game hooks
typedef void* (__fastcall* LineFn_t)(void* self, void* edx, float* out, float mn, float mx, int mode, void* unit);
struct LineArgs { bool valid; float mn, mx; int mode; };
static LineArgs g_lineArgs = { false, 0, 0, 0 };
static void* __fastcall LineHook(void* self, void* edx, float* out, float mn, float mx, int mode, void* unit)
{
    u32 ctl = (u32)self;
    g_ctl = ctl;
    g_lineArgs = { true, mn, mx, mode };
    RotTimeout();
    u32 cur = 0, start = 0;
    bool wrote = false;
    if (g_rot.active) {
        // Alt (part of the Ctrl+Alt+left gesture) switches the game's line builder to "centre on the drag
        // start" mode; the input handler sets this flag every frame, so clearing it here is enough
        __try { *(BYTE*)(ctl + CTL_ALTMODE) = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        RotCapture(ctl);
        ReadU32(ctl + CTL_DRAG + 8, cur);
        ReadU32(ctl + CTL_DRAG + 0xC, start);
        g_rot.wrotePicks = false;
        RotPreview(start, cur);
        wrote = g_rot.wrotePicks;
    }
    void* r = ((LineFn_t)LINE_FN)(self, edx, out, mn, mx, mode, unit);
    // we leave in one would come back later as the "cursor position" and run the preview away.
    if (wrote) RestorePicks(start, cur);
    return r;
}

// object per unit instead, each from a one-unit list and that unit's own rotated line, so the preview
// shows the formation exactly as it will be ordered.
typedef void* (__fastcall* PrevFn_t)(void* obj, void* edx, u32 battle, u32 list, float* lineOut, int fshort, float width);
typedef void* (__cdecl* AllocFn_t)(u32 size);
typedef void (__cdecl* FreeFn_t)(void* p, u32 size);
typedef void (__fastcall* ThisFn_t)(void* self);
typedef bool (__fastcall* ValidFn_t)(void* obj, void* edx, u32 battle);
typedef void (__fastcall* PushFn_t)(void* list, void* edx, void* obj);
typedef bool (__fastcall* VBoolFn_t)(void* self);
typedef short* (__fastcall* AngleFn_t)(void* drag, void* edx, short* out, u32 unit);

static void FreePreview(void* o)
{
    ((ThisFn_t)PREV_DTOR1)((BYTE*)o + 0x30);
    ((ThisFn_t)PREV_DTOR2)((BYTE*)o + 0x18);
    ((FreeFn_t)GAME_FREE)(o, 0x48);
}

struct PrevRestore { u32 sel, cnt, arr; };
static PrevRestore g_prevRestore = { 0, 0, 0 };
static bool g_previewBroken = false;

static void* PreviewGroup(void* obj, void* edx, u32 battle, u32 list, float* lineOut, int fshort, float width, bool& done)
{
    done = false;
    u32 ctl = g_ctl, sel = 0, cnt = 0, arr = 0, startPk = 0, curPk = 0, vt = 0, vf8 = 0, i3b8 = 0;
    float f3b4 = 0, f3bc = 0;
    if (g_previewBroken || !g_rot.active || !g_rot.valid || g_rot.n < 1 || !g_rot.havePlan || !ctl || !g_lineArgs.valid) return nullptr;
    if (!ReadU32(ctl + CTL_SEL, sel) || sel + 0x20 != list || !ReadU32(sel + 0x3C, cnt) || !ReadU32(sel + 0x40, arr) || !arr ||
        (int)cnt != g_rot.n || !ReadU32(ctl + CTL_DRAG + 0xC, startPk) || !startPk || !ReadU32(ctl + CTL_DRAG + 8, curPk) || !curPk)
        return nullptr;
    // the caller replaces or drops our object in these modes: leave them to the game
    if (!ReadF(ctl + 0x3B4, f3b4) || f3b4 != 0 || !ReadU32(ctl + 0x3B8, i3b8) || i3b8 || !ReadF(ctl + 0x3BC, f3bc) || f3bc != 0) return nullptr;
    if (!ReadU32(sel, vt) || !ReadU32(vt + 8, vf8) || !((VBoolFn_t)vf8)((void*)sel)) return nullptr;
    int idx[MAX_UNITS];
    for (u32 i = 0; i < cnt; ++i) {
        u32 unit = 0; ReadU32(arr + i * 4, unit);
        int k = 0; while (k < g_rot.n && g_rot.units[k].unit != unit) ++k;
        if (k == g_rot.n) return nullptr;
        idx[i] = k;
    }
    void* last = nullptr;
    g_prevRestore = { sel, cnt, arr };
    for (u32 i = 0; i < cnt; ++i) {
        const UnitGeo& u = g_rot.units[idx[i]];
        const Line& L = g_rot.lines[idx[i]];
        *(u32*)(sel + 0x3C) = 1; *(u32*)(sel + 0x40) = arr + i * 4;
        PickWrite(startPk, L.x0, L.z0);
        PickWrite(curPk, L.x1, L.z1);
        float out[8] = {};
        ((LineFn_t)LINE_FN)((void*)ctl, nullptr, out, g_lineArgs.mn, g_lineArgs.mx, g_lineArgs.mode, (void*)u.unit);
        short ang = 0; short* pa = ((AngleFn_t)ANGLE_FN)((void*)(ctl + CTL_DRAG), nullptr, &ang, u.unit);
        int fs = (fshort & 0xFFFF0000) | (unsigned short)(pa ? *pa : ang);
        float w = u.w > 0 ? fminf(fmaxf(u.w, g_lineArgs.mn), g_lineArgs.mx) : width;
        if (i == cnt - 1) {
            last = ((PrevFn_t)PREV_FN)(obj, edx, battle, list, out, fs, w);
        } else {
            void* o = ((AllocFn_t)GAME_ALLOC)(0x48);
            if (!o) continue;
            ((PrevFn_t)PREV_FN)(o, nullptr, battle, list, out, fs, w);
            if (((ValidFn_t)PREV_VALID)(o, nullptr, battle)) ((PushFn_t)PREV_PUSH)((void*)(ctl + 0x574), nullptr, o);
            else FreePreview(o);
        }
    }
    *(u32*)(sel + 0x3C) = cnt; *(u32*)(sel + 0x40) = arr;
    g_prevRestore.sel = 0;
    RestorePicks(startPk, curPk);
    done = true;
    return last;
}

static void* __fastcall PreviewHook(void* obj, void* edx, u32 battle, u32 list, float* lineOut, int fshort, float width)
{
    bool done = false; void* r = nullptr;
    __try { r = PreviewGroup(obj, edx, battle, list, lineOut, fshort, width, done); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        done = false; g_previewBroken = true;
        if (g_prevRestore.sel) { *(u32*)(g_prevRestore.sel + 0x3C) = g_prevRestore.cnt; *(u32*)(g_prevRestore.sel + 0x40) = g_prevRestore.arr; g_prevRestore.sel = 0; }
        Log("  exception in group preview: per-unit preview disabled");
    }
    if (done) return r;
    return ((PrevFn_t)PREV_FN)(obj, edx, battle, list, lineOut, fshort, width);
}

// its own copy of the selected units. We only note which command belongs to the rotate-drag here.
typedef void* (__fastcall* CmdFn_t)(void* self, void* edx, int flag, u32 a2, u32 battle, u32 cur, u32 start);
static void* __fastcall CmdHook(void* self, void* edx, int flag, u32 a2, u32 battle, u32 cur, u32 start)
{
    RotTimeout();
    bool mine = g_rot.active && !g_rot.cmd;
    if (mine) { RotCapture(g_ctl); RotTrack(start, cur); }
    void* r = ((CmdFn_t)CMD_FN)(self, edx, flag, a2, battle, cur, start);
    if (mine) g_rot.cmd = (u32)r;
    return r;
}

// The game turns an order whose line ends off-screen into a plain move to that end point. The line of a turned unit can
// end off-screen although the pointer is not, so for our own orders the end point always counts as in view.
static bool g_ordering = false;   // ExecHook is running one of our rewritten orders
typedef int (__fastcall* InViewFn_t)(void* frustum, void* edx, void* seg);
static int __fastcall InViewHook(void* frustum, void* edx, void* seg)
{
    int r = ((InViewFn_t)INVIEW_FN)(frustum, edx, seg);
    if (g_ordering && (r == 1 || r == 2)) {
        Log("    line end is off-screen: treating it as in view");
        return 0;
    }
    return r;
}

// Running a command: for a rotate-drag, run it once per unit with the handler's unit list cut down to
// that unit and the picks set to that unit's rotated line. The order copies the unit list, so pointing
// the list into the original array for one entry and restoring it afterwards is safe.
typedef void (__fastcall* ExecFn_t)(void* cmd, void* edx, u32 ctl);
static void __fastcall ExecHook(void* cmdp, void* edx, u32 ctl)
{
    u32 cmd = (u32)cmdp;
    if (!g_rot.active || !g_rot.cmd || cmd != g_rot.cmd) { ((ExecFn_t)EXEC_FN)(cmdp, edx, ctl); return; }
    g_rot.active = false;
    BYTE kind = 1; u32 h = 0, cnt = 0, arr = 0, cur = 0, start = 0;
    ReadU32(cmd + CMD_HANDLER, h); ReadU32(cmd + 8, cur); ReadU32(cmd + 0xC, start);
    __try { kind = *(BYTE*)cmd; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    float dx = 0, dz = 0;
    bool ok = g_rot.valid && kind == 0 && h && cur && start && ReadU32(h + 0x28, cnt) && ReadU32(h + 0x2C, arr) && arr &&
              (int)cnt == g_rot.n;
    // the handler's list must hold the units we planned for, in any order
    UnitGeo geo[MAX_UNITS];
    for (u32 i = 0; ok && i < cnt; ++i) {
        u32 unit = 0; ReadU32(arr + i * 4, unit);
        int k = 0; while (k < g_rot.n && g_rot.units[k].unit != unit) ++k;
        if (k == g_rot.n) ok = false; else geo[i] = g_rot.units[k];
    }
    Line lines[MAX_UNITS]; float gx = 0, gz = 0;
    if (ok && g_rot.mode == MODE_MOVE && !g_rot.moveInit) MoveUpdate();   // released before the first preview frame
    if (ok) ok = ComputePlan(geo, (int)cnt, lines, gx, gz, dx, dz);
    if (!ok) {
        Log("  order passed through unchanged (drag too short, selection changed or unsupported order)");
        Log("drag end");
        ((ExecFn_t)EXEC_FN)(cmdp, edx, ctl);
        return;
    }
    Log("  order (%s): facing (%.3f, %.3f), %u unit(s), centre (%.2f, %.2f)", g_rot.mode == MODE_MOVE ? "move" : "rotate",
        -dz, dx, cnt, gx, gz);
    // The line is built from the command's start pick (the runner points ctl's start at it) and from
    // ctl's own cursor pick, so write that one as well.
    u32 ctlCur = 0; ReadU32(ctl + CTL_DRAG + 8, ctlCur);
    BYTE altMode = *(BYTE*)(ctl + CTL_ALTMODE);
    *(BYTE*)(ctl + CTL_ALTMODE) = 0; *(BYTE*)(cmd + 1) = 0;   // no Alt line mode for our orders
    Log("    picks: cmd start %08X cur %08X, ctl cur %08X", start, cur, ctlCur);
    for (u32 i = 0; i < cnt; ++i) {
        if (cnt > 1) { *(u32*)(h + 0x28) = 1; *(u32*)(h + 0x2C) = arr + i * 4; }
        PickWrite(start, lines[i].x0, lines[i].z0);
        PickWrite(cur, lines[i].x1, lines[i].z1);
        if (ctlCur && ctlCur != cur) PickWrite(ctlCur, lines[i].x1, lines[i].z1);
        Log("    unit %08X -> line (%.2f, %.2f)-(%.2f, %.2f)", geo[i].unit, lines[i].x0, lines[i].z0, lines[i].x1, lines[i].z1);
        g_ordering = true;
        __try { ((ExecFn_t)EXEC_FN)(cmdp, edx, ctl); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("    exception while ordering unit %u", i); }
        g_ordering = false;
    }
    *(u32*)(h + 0x28) = cnt; *(u32*)(h + 0x2C) = arr;
    *(BYTE*)(ctl + CTL_ALTMODE) = altMode;
    Log("drag end");
}

// refuse while the cursor is over a unit. While one of our drags is held, both say yes, so the ghost
// stays visible next to (and on top of) the unit; our line hooks then place it.
// Only safe when both drag picks exist and carry a ground point: in the first frame of a drag the start
static bool DragPicksUsable(u32 drag)
{
    u32 cur = 0, start = 0, g = 0, n = 0, arr = 0; BYTE cancelled = 1;
    if (!drag || !ReadU32(drag + 8, cur) || !cur || !ReadU32(drag + 0xC, start) || !start) return false;
    if (!ReadU32(start + 0x10, g) || !g) return false;
    __try { cancelled = *(BYTE*)(drag + 0x25); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (cancelled) return false;
    if (ReadU32(cur + 0x10, g) && g) return true;
    return ReadU32(cur + 8, n) && n && ReadU32(cur + 0xC, arr) && arr;    // over a unit: the soldier hits
}
typedef int (__fastcall* DragKindFn_t)(void* drag);
static int __fastcall DragKindHook(void* drag)
{
    int r = ((DragKindFn_t)DRAGKIND_FN)(drag);
    if (r == 5 && g_rot.active && !g_rot.released && g_rot.mode == MODE_MOVE && DragPicksUsable((u32)drag)) {
        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 2000) { lastLog = GetTickCount(); Log("  preview: game says drag too short, drawing the ghost anyway"); }
        return 0;
    }
    return r;
}
typedef bool (__fastcall* PrevOkFn_t)(void* list, void* edx, u32 pick);
static bool __fastcall PrevOkHook(void* list, void* edx, u32 pick)
{
    bool r = ((PrevOkFn_t)PREVOK_FN)(list, edx, pick);
    if (!r && g_rot.active && !g_rot.released && g_rot.mode == MODE_MOVE && g_ctl && DragPicksUsable(g_ctl + CTL_DRAG)) return true;
    return r;
}

// Election guard. Called with ecx = government object (election+4); the election object is the caller's EBP.
// candidate list. If there aren't that many candidates, report the government as re-elected (score 50).
// a lost election draws, we call that same refill; inside the election each later draw is preceded by a refill.
static const u32 POOL_REFILL_FN = At(0x00891830);
typedef void (__fastcall* PoolRefillFn_t)(u32 gov, u32 edx, u32 flag);
static bool PoolCanRefill(u32 gov)
{
    u32 f = 0, x = 0, c = 0;
    return ReadU32(gov + 0xAC, f) && f && ReadU32(f + 0x6CC, x) && x && ReadU32(x + 0xF8, c) && c;
}
static bool PoolCount(u32 election, u32& have)
{
    u32 list = 0;
    return ReadU32(election + 0x10, list) && list && ReadU32(list + 0xC, have);
}
typedef int (__fastcall* ElectScoreFn_t)(u32 gov);
static int __cdecl ElectScoreImpl(u32 gov, u32 election)
{
    int r = ((ElectScoreFn_t)ELECT_SCORE_FN)(gov);
    if (r >= 50) return r;
    u32 have = 0, extra = 0;
    if (!PoolCount(election, have)) {
        Log("election: government lost (score %d), candidate list unreadable; keeping the government to avoid a crash", r);
        return 50;
    }
    bool canRefill = PoolCanRefill(gov);
    if (have < 5 && canRefill) {
        u32 before = have;
        bool ok = true;
        __try { ((PoolRefillFn_t)POOL_REFILL_FN)(gov, 0, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (!ok || !PoolCount(election, have)) {
            Log("election: refilling the candidate pool failed; keeping the government to avoid a crash");
            return 50;
        }
        Log("election: candidate pool had %u, the game created new candidates, now %u", before, have);
    }
    if (!ReadU32(gov + 0xC0, extra) || extra > 64) extra = 64;
    u32 need = canRefill ? 5 : 5 + extra;   // with a capital, the election refills before each later draw
    if (have < need) {
        Log("election: government lost (score %d) but only %u candidate(s) for up to %u posts%s; keeping the government to avoid the game's crash",
            r, have, need, canRefill ? "" : " and no capital to create new ones");
        return 50;
    }
    Log("election: government lost (score %d), %u candidates; normal election, new cabinet", r, have);
    return r;
}
static __declspec(naked) void ElectScoreHook()
{
    __asm {
        push ebp            // election object (caller's this)
        push ecx            // government
        call ElectScoreImpl
        add esp, 8
        ret
    }
}

// Keyboard poll: while one of our drags is held, hide Alt and Ctrl from the game (camera keys like WASD
// do nothing while a modifier is down, and the order shouldn't pick up modifier flags). The mod itself
// reads these keys from Windows, not from this buffer.
typedef bool (__cdecl* KbdFn_t)();
static bool __cdecl KbdHook()
{
    bool r = ((KbdFn_t)KBD_FN)();
    if (g_rot.active && !g_rot.released) {
        static const BYTE mods[] = { 0x1D, 0x9D, 0x38, 0xB8 };   // DIK_LCONTROL, RCONTROL, LMENU, RMENU
        __try {
            for (BYTE k : mods) { ((BYTE*)KBD_STATE)[k] = 0; ((BYTE*)KBD_PREV)[k] = 0; }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}

// before any drag (the hover state tells which unit is under the cursor on Alt+left-down).
typedef void (__fastcall* HoverFn_t)(void* self, void* edx, u32 pick, float t);
static void __fastcall HoverHook(void* self, void* edx, u32 pick, float t)
{
    if (self) g_ctl = (u32)self - CTL_HOVER;
    ((HoverFn_t)HOVER_FN)(self, edx, pick, t);
}

static bool CheckCall(u32 site, u32 target)
{
    BYTE b[5];
    __try { memcpy(b, (void*)site, 5); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return b[0] == 0xE8 && (u32)(*(int*)(b + 1)) + site + 5 == target;
}
static void PatchCall(u32 site, u32 target)
{
    BYTE b[5] = { 0xE8 }; int rel = (int)(target - (site + 5)); memcpy(b + 1, &rel, 4);
    DWORD old; VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)site, b, 5);
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
}

// ---------------------------------------------------------------- campaign: slow turns
// The game keeps its narrow strings in one memory block per thread. When the block is full, the game tidies it, which
// walks every entry, and it makes the block bigger only if tidying freed nothing at all. Names of rebuilt interface
// parts pile up in it turn after turn. Once it is nearly full, tidying frees a few bytes, they are used up at once,
// and the game tidies again for almost every new string. If the block is still more than three quarters full after
// tidying, double it right away, the same way the game does it. (The same fix as in EmpireSlowTurnFix.)
static const u32 TIDY_CALL = At(0x004B8A28), TIDY_FN = At(0x004B9F70), STORE_TLS_INDEX = At(0x0132EB60);
static const BYTE TIDY_BEFORE[] = { 0x3B, 0x08, 0x0F, 0x82, 0x3E, 0x01, 0x00, 0x00, 0x6A, 0x00 };
static const u32 MAX_GROW_FROM = 0x10000000;       // never double a block of 256 MB or more

struct TextEntry { BYTE* text; WORD len, room; int refs; };
struct TextStore { u32 cap; BYTE *start, *cur, *end, *settled; u32 pad[3]; TextEntry* entries; u32 count; };

typedef void (__cdecl* TidyFn_t)(int);
static TidyFn_t g_tidy = nullptr;       // what the call went to before: TIDY_FN, or another mod's wrapper around it

static void GrowTextStore(TextStore* s)
{
    u32 cap = s->cap * 2;
    BYTE* old = s->start;
    BYTE* b = (BYTE*)HeapAlloc(GetProcessHeap(), 0, cap);
    if (!b) { Log("no memory for a %u byte text store, left as it is", cap); return; }
    memcpy(b, old, s->end - old);
    for (u32 i = 0; i < s->count; i++)
        if (s->entries[i].refs >= 0) s->entries[i].text = b + (s->entries[i].text - old);
    s->cur = b + (s->cur - old);
    s->settled = b + (s->settled - old);
    s->start = b; s->cap = cap; s->end = b + cap;
    HeapFree(GetProcessHeap(), 0, old);
    if (cap >= 0x100000) Log("text store enlarged to %u bytes (%u entries)", cap, s->count);
}

static void __cdecl TidyAndGrow(int how)
{
    g_tidy(how);
    TextStore* s = (TextStore*)TlsGetValue(*(DWORD*)STORE_TLS_INDEX);
    if (s && s->end == s->start + s->cap && s->cap < MAX_GROW_FROM && (u32)(s->cur - s->start) > s->cap / 4 * 3) GrowTextStore(s);
}

static bool TidyCodeIsExpected()
{
    __try {
        const BYTE* c = (const BYTE*)TIDY_CALL;
        return !memcmp(c - sizeof TIDY_BEFORE, TIDY_BEFORE, sizeof TIDY_BEFORE) && c[0] == 0xE8;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void InstallSlowTurnFix()
{
    if (!TidyCodeIsExpected()) {
        Log("text store code differs: slow turn fix disabled");
        return;
    }
    u32 target = TIDY_CALL + 5 + *(const int*)(TIDY_CALL + 1);
    if (target != TIDY_FN) Log("another mod already redirects the tidy call (to %08X), building on it", target);
    g_tidy = (TidyFn_t)target;
    PatchCall(TIDY_CALL, (u32)TidyAndGrow);
    Log("slow turn fix active");
}

// ---------------------------------------------------------------- unit control and election hooks
static bool g_hooksOn = false;
static void InstallHooks()
{
    if (!CheckCall(LINE_SITE, LINE_FN) || !CheckCall(CMD_SITE1, CMD_FN) || !CheckCall(CMD_SITE2, CMD_FN) ||
        !CheckCall(EXEC_SITE, EXEC_FN) || !CheckCall(PREV_SITE, PREV_FN)) {
        Log("Empire.exe code does not match the expected 1.5.0.0 build: unit control disabled");
        return;
    }
    PatchCall(LINE_SITE, (u32)LineHook);
    PatchCall(CMD_SITE1, (u32)CmdHook);
    PatchCall(CMD_SITE2, (u32)CmdHook);
    PatchCall(EXEC_SITE, (u32)ExecHook);
    PatchCall(PREV_SITE, (u32)PreviewHook);
    if (CheckCall(HOVER_SITE, HOVER_FN)) PatchCall(HOVER_SITE, (u32)HoverHook);
    else Log("hover call site differs: Alt+drag move disabled");
    if (CheckCall(DRAGKIND_SITE, DRAGKIND_FN) && CheckCall(PREVOK_SITE, PREVOK_FN)) {
        PatchCall(DRAGKIND_SITE, (u32)DragKindHook);
        PatchCall(PREVOK_SITE, (u32)PrevOkHook);
    } else Log("preview condition call sites differ: the ghost may vanish near the grabbed unit");
    if (CheckCall(ELECT_SITE_A, ELECT_SCORE_FN) && CheckCall(ELECT_SITE_B, ELECT_SCORE_FN)) {
        PatchCall(ELECT_SITE_A, (u32)ElectScoreHook);
        PatchCall(ELECT_SITE_B, (u32)ElectScoreHook);
    } else Log("election call sites differ: election crash guard disabled");
    if (CheckCall(INVIEW_SITE, INVIEW_FN)) PatchCall(INVIEW_SITE, (u32)InViewHook);
    else Log("view check call site differs: rotates whose line ends off-screen become moves");
    if (CheckCall(KBD_SITE, KBD_FN)) PatchCall(KBD_SITE, (u32)KbdHook);
    else Log("keyboard poll call site differs: camera keys stay blocked while dragging");
    g_hooksOn = true;
    Log("hooks installed");
}

// ---------------------------------------------------------------- window messages
static WNDPROC g_origWndProc = nullptr;
static HWND g_gameWnd = nullptr;

enum LState { L_IDLE, L_PENDING, L_SELECTING, L_DRAG, L_SWALLOW };
static LState g_lstate = L_IDLE;
static LPARAM g_ldownPos = 0;
static WPARAM g_ldownW = 0;
static const int DRAG_PIXELS = 6;
static bool g_altUsed = false;   // an Alt+left press happened: swallow the following Alt release
static int g_lmode = MODE_ROTATE;
static u32 g_lunit = 0;          // move mode: the grabbed unit
static bool g_lselect = false;   // move mode: the grabbed unit has to be selected first
static DWORD g_lselTick = 0;

static LRESULT Orig(HWND h, UINT m, WPARAM w, LPARAM l) { return CallWindowProcW(g_origWndProc, h, m, w, l); }
static WPARAM LtoR(WPARAM w) { return (w & ~(WPARAM)MK_LBUTTON) | MK_RBUTTON; }

static LRESULT CALLBACK Hook_WndProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (!g_hooksOn) return Orig(h, msg, w, l);
    switch (msg) {
    case WM_RBUTTONDOWN:
        if ((w & MK_CONTROL) && g_lstate == L_IDLE) RotBegin("ctrl+right");
        break;
    case WM_RBUTTONUP:
        if (g_rot.active && !g_rot.released && g_lstate == L_IDLE) {
            LRESULT r = Orig(h, msg, w, l);
            g_rot.released = true; g_rot.releaseTick = GetTickCount();
            return r;
        }
        break;
    case WM_LBUTTONDOWN:
        // Alt+left-drag on a unit: move it (Ctrl held: rotate it about its centre).
        // Ctrl+Alt+left-drag elsewhere: rotate the selection in place. Plain Alt+left elsewhere: the game's.
        if ((GetKeyState(VK_MENU) & 0x8000) && g_lstate == L_IDLE && !(w & MK_RBUTTON)) {
            g_altUsed = true;
            u32 unit = HoverUnit();
            if (unit) { g_lmode = MODE_MOVE; g_lunit = unit; g_lselect = !InSelection(unit); }
            else if (w & MK_CONTROL) { g_lmode = MODE_ROTATE; g_lunit = 0; g_lselect = false; }
            else break;
            g_lstate = L_PENDING; g_ldownPos = l; g_ldownW = w;
            SetCapture(h);
            return 0;                                   // held back until we know click vs drag
        }
        break;
    case WM_MOUSEMOVE:
        if (g_lstate == L_PENDING) {
            int dx = GET_X_LPARAM(l) - GET_X_LPARAM(g_ldownPos), dy = GET_Y_LPARAM(l) - GET_Y_LPARAM(g_ldownPos);
            if (dx * dx + dy * dy < DRAG_PIXELS * DRAG_PIXELS) return 0;
            if (g_lselect) {                            // select the grabbed unit first (a plain click on it)
                WPARAM cw = g_ldownW & ~(WPARAM)(MK_CONTROL | MK_SHIFT);
                Orig(h, WM_LBUTTONDOWN, cw, g_ldownPos);
                Orig(h, WM_LBUTTONUP, cw & ~(WPARAM)MK_LBUTTON, g_ldownPos);
                g_lstate = L_SELECTING; g_lselTick = GetTickCount();
                Log("alt+drag: selecting unit %08X first", g_lunit);
                return 0;
            }
            g_lstate = L_SELECTING;                     // already selected: start right away
        }
        if (g_lstate == L_SELECTING) {
            if (g_lunit && !InSelection(g_lunit)) {     // the game selects on its next frame
                if (GetTickCount() - g_lselTick > 400) { Log("alt+drag: unit %08X could not be selected (not ours?)", g_lunit); g_lstate = L_SWALLOW; }
                return 0;
            }
            g_lstate = L_DRAG;
            if (g_lmode == MODE_MOVE) RotBegin((w & MK_CONTROL) ? "ctrl+alt+left on unit" : "alt+left on unit", MODE_MOVE, g_lunit);
            else RotBegin("ctrl+alt+left");
            Orig(h, WM_RBUTTONDOWN, LtoR(g_ldownW), g_ldownPos);
        }
        if (g_lstate == L_SWALLOW) return 0;
        if (g_lstate == L_DRAG) return Orig(h, msg, LtoR(w), l);
        break;
    case WM_LBUTTONUP:
        if (g_lstate == L_SELECTING || g_lstate == L_SWALLOW) {   // released before the drag could start
            g_lstate = L_IDLE;
            ReleaseCapture();
            return 0;
        }
        if (g_lstate == L_PENDING) {                    // it was a click: replay it unchanged
            g_lstate = L_IDLE;
            ReleaseCapture();
            Orig(h, WM_LBUTTONDOWN, g_ldownW, g_ldownPos);
            return Orig(h, msg, w, l);
        }
        if (g_lstate == L_DRAG) {
            g_lstate = L_IDLE;
            ReleaseCapture();
            LRESULT r = Orig(h, WM_RBUTTONUP, LtoR(w) & ~(WPARAM)MK_RBUTTON, l);
            g_rot.released = true; g_rot.releaseTick = GetTickCount();
            return r;
        }
        break;
    case WM_SYSKEYUP:
        // releasing Alt after a Ctrl+Alt click would open the window menu (and pause a windowed game)
        if (w == VK_MENU && g_altUsed) { g_altUsed = false; return 0; }
        break;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == SC_KEYMENU && l == 0 && g_altUsed) { g_altUsed = false; return 0; }
        break;
    case WM_CAPTURECHANGED:
    case WM_KILLFOCUS:
        if (g_lstate != L_IDLE && msg == WM_KILLFOCUS) {   // focus lost mid-drag: end it cleanly
            if (g_lstate == L_DRAG) { Orig(h, WM_RBUTTONUP, 0, g_ldownPos); g_rot.released = true; g_rot.releaseTick = GetTickCount(); }
            g_lstate = L_IDLE;
        }
        break;
    }
    return Orig(h, msg, w, l);
}

static BOOL CALLBACK FindGameWindow(HWND h, LPARAM)
{
    DWORD pid; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) { g_gameWnd = h; return FALSE; }
    return TRUE;
}

static DWORD WINAPI WindowWatcher(LPVOID)
{
    for (int i = 0; i < 1200 && !g_gameWnd; ++i) { EnumWindows(FindGameWindow, 0); if (!g_gameWnd) Sleep(500); }
    if (!g_gameWnd) { Log("game window not found"); return 0; }
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)Hook_WndProc);
    Log("subclassed game window %p", g_gameWnd);
    return 0;
}

// ---------------------------------------------------------------- exports
extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, LPUNKNOWN outer)
{
    if (!LoadRealDll()) return E_FAIL;
    return g_realCreate(inst, ver, riid, out, outer);
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        InitializeCriticalSection(&g_logLock);
        OpenLog(self);
        Log("ETW Unit Control 1.2 loaded (rotate in place: Ctrl+right-drag / Ctrl+Alt+left-drag; move: Alt+left-drag on a unit)");
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* base = wcsrchr(exe, L'\\'); base = base ? base + 1 : exe;
        if (_wcsicmp(base, L"Empire.exe") == 0) {
            Log("Empire.exe loaded at %08X", EXE_BASE);
            InstallHooks();
            InstallSlowTurnFix();
            CloseHandle(CreateThread(nullptr, 0, WindowWatcher, nullptr, 0, nullptr));
        } else {
            Log("host is %ls, not Empire.exe: proxy only", base);
        }
    }
    return TRUE;
}
