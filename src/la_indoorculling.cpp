// LA_IndoorCulling v1.1 - Union plugin for Gothic 2 NotR 2.6 fix
// License: MIT (see LICENSE). Own code, no SDK headers; structure like the other LA_* plugins (single source, 32-bit DLL
// with static runtime, loaded from System\Autorun by Union, code check against the Steam Gothic2.exe before patching,
// ini, log). Addresses and their evidence: doc\ADDRESSES.md, analysis: doc\ANALYSE.md.
// Grew out of an unreleased cobweb-only build (LA_SectorWebs).
//
// Problem: indoor decoration (e.g. cobwebs in the Khorinis sewers) pokes up through the outdoor ground with renderer
// replacements. The original engine never draws a vob whose ground polygon belongs to an indoor sector while the
// camera is outside, unless that sector is activated through a visible portal (zCBspBase::AddVobsToRenderListOutdoor
// 0x0052E4D0 skips such vobs; only zCBspSector::ActivateSectorRec 0x005345E0 adds them). Renderer replacements that
// draw every vob with "show visual" set do not know about sectors.
//
// What the plugin does: at world start it collects the static decoration vobs whose ground polygon lies in an indoor
// sector (Mode: alpha = only visuals with alpha-tested / alpha-blended materials, all = every one, list = the Visuals
// names). "Static decoration" = exact class zCVob (never NPCs, items, mobs, lights, triggers, movers, ...), physics off,
// every ancestor in the vob tree static too, visual = static mesh or decal. It holds one reference per vob (the
// engine's own reference count, so a pointer can never dangle). After every zCBspTree::Render call (call site
// 0x00621830 in zCWorld::Render) it sets the per-vob "show visual" bit (zCVob +0x104 bit 0) to the engine's own
// sector result:
//   - the engine's sector pass ran this frame (zCBspTree +0x88 advanced): visible = sector activated this frame
//     (zCBspSector +0x3C == bspFrameCtr 0x008D4944), exactly the original rule;
//   - otherwise (a renderer replacement skips that pass): visible = the camera's sector (same downward ray as the
//     engine, zCBspTree::Render 0x00530681..0x0053073B) or a sector one portal away from it.
// Only that bit is written - never the visual, position or anything else. Before every oCGame::WriteSavegame
// 0x006C5250 all hidden vobs are shown again, so nothing of this reaches a savegame. A vob whose bit was changed by
// someone else (script, mod) is left alone from then on. With an unknown camera nothing is hidden.
// v1.1: every bit the plugin writes is also published in a change channel (include\la_ic_show_channel.h, export
// LA_IndoorCulling_GetShowChannel), so other modules can follow the changes without polling every vob.
#define LAIC_VERSION "v1.1"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <wctype.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <unordered_map>
#include <vector>

#include "../include/la_ic_show_channel.h"

namespace laic {

constexpr uint32_t kImageBase = 0x00400000;
constexpr uint32_t kExeSize = 9038140;  // Steam Gothic2.exe 2.6 fix

// ---- engine addresses (Steam Gothic2.exe 2.6 fix, 9,038,140 bytes); evidence in doc\ADDRESSES.md -------------------
constexpr uint32_t kOGame = 0x00AB0884;          // oCGame* ogame
constexpr uint32_t kGameWorld = 0x08;            // zCSession::world
constexpr uint32_t kActiveCam = 0x008D7F94;      // zCCamera* zCCamera::activeCam
constexpr uint32_t kCamVob = 0x920;              // zCCamera: connected vob (camera position = its trafo)
constexpr uint32_t kBspFrameCtr = 0x008D4944;    // bspFrameCtr (= zCBspTree +0x88 while Render runs)
constexpr uint32_t kRayDepth = 0x00831BE8;       // float 50000: length of the engine's downward camera ray
constexpr uint32_t kRenderCall = 0x00621830;     // zCWorld::Render: call zCBspTree::Render (ecx = tree)
constexpr uint32_t kBspRender = 0x00530080;      // zCBspTree::Render
constexpr uint32_t kWriteSave = 0x006C5250;      // oCGame::WriteSavegame(int, int)
constexpr uint32_t kWriteSaveBack = 0x006C5256;  //   after the replaced "mov eax,fs:[0]"
constexpr uint32_t kTraceRay = 0x00532550;       // zCBspTree::TraceRay(start, end, flags, inters&, poly*&, vobs*), ret 0x18
constexpr uint32_t kRelease = 0x0040C310;        // zCObject::Release
constexpr uint32_t kVtblDecal = 0x00832084;      // zCDecal vtable
constexpr uint32_t kVtblProgMesh = 0x008329CC;   // zCProgMeshProto vtable
constexpr uint32_t kVtblMesh = 0x008322BC;       // zCMesh vtable
constexpr uint32_t kVtblVob = 0x0083997C;        // zCVob vtable (exact class zCVob; every subclass has its own)
constexpr uint32_t kVtblLevelCompo = 0x00839904; // zCVobLevelCompo vtable (static world part; allowed as an ancestor)
constexpr int kCamRayFlags = 0x60;               // flags of the engine's camera ray (0x005306D2 push 0x60)

// zCWorld / zCTree<zCVob>
constexpr uint32_t kWorldVobTree = 0x24;  // embedded root node
constexpr uint32_t kWorldBsp = 0x1AC;     // embedded zCBspTree
constexpr uint32_t kTreeFirstChild = 0x04, kTreeNext = 0x08, kTreeData = 0x10;
// zCBspTree
constexpr uint32_t kBspSectors = 0x40, kBspNumSectors = 0x48, kBspMode = 0x58, kBspFrame = 0x88;
// zCBspSector
constexpr uint32_t kSectorName = 0x00, kSectorPortals = 0x24, kSectorNumPortals = 0x2C, kSectorActivated = 0x3C;
// zCPolygon / zCMaterial
constexpr uint32_t kPolyMaterial = 0x18, kPolyFlags = 0x31;
constexpr uint8_t kPolyFlagPortal = 0x03, kPolyFlagSector = 0x08;
constexpr uint32_t kMatSectorFront = 0x44, kMatSectorBack = 0x48;
// zCObject / zSTRING / zCVob / zCDecal
constexpr uint32_t kObjRefCtr = 0x04, kObjName = 0x10;
constexpr uint32_t kStrData = 0x08, kStrLen = 0x0C;
constexpr uint32_t kVobTreeNode = 0x24, kVobTrafo = 0x3C, kVobBBoxMin = 0x7C, kVobBBoxMax = 0x88;
constexpr uint32_t kVobHomeWorld = 0xB8, kVobGroundPoly = 0xBC, kVobVisual = 0xC8, kVobFlags = 0x104;
constexpr uint8_t kVobShowVisual = 0x01, kVobPhysics = 0x08, kVobStatic = 0x10;
constexpr uint32_t kDecalMaterial = 0x34, kMatTexture = 0x34;
// zCMaterial colour alpha byte / alpha blend function (0 default, 1 none, 2 blend, 3 add, 4 sub, 5 mul, 6 mul2)
constexpr uint32_t kMatColorAlpha = 0x3B, kMatAlphaFunc = 0x74;
constexpr uint32_t kTexFlags = 0x88;  // zCTexture: bit 0 = has alpha (zCTexture::HasAlpha via the subobject at +0x54)
constexpr uint8_t kTexHasAlpha = 0x01;  // set by zCTexture::CacheInNamed (0x005F737A..) when the texture is cached in
constexpr uint32_t kResCacheState = 0x4C;  // zCResource: cache state = byte & 3 (3 = cached in, zCResource::CacheIn 0x005C4A50)
constexpr uint8_t kResCachedIn = 3;
// zCProgMeshProto submeshes / zCMesh polygons
constexpr uint32_t kProgSubMeshes = 0xA4, kProgNumSubMeshes = 0xA8, kSubMeshStride = 0x58, kSubMeshMaterial = 0x00;
constexpr uint32_t kMeshNumPolys = 0x34, kMeshPolyList = 0x44;

// bounds for data-derived counts (no unbounded walk over engine data)
constexpr int kMaxSectors = 100000;
constexpr int kMaxPortals = 100000;
constexpr int kMaxVobNodes = 4000000;
constexpr int kMaxNameLen = 260;
constexpr int kMaxSubMeshes = 1024;
constexpr int kMaxMeshPolys = 500000;
constexpr int kMaxVobDiagLines = 100;  // Diag: per-vob lines per scan
constexpr int kPendingPerFrame = 256;  // Mode=alpha: undecided vobs re-checked per frame
constexpr int kMovedPerFrame = 128;    // collected vobs whose position is re-checked per frame

// ---- settings ----------------------------------------------------------------------------------
int g_enabled = 1;
int g_mode = 0;         // 0 = alpha (default), 1 = all, 2 = list
bool g_modeInvalid = false;  // the ini had an unknown Mode value (logged, alpha used)
int g_source = 0;      // 0 = engine sector pass when it ran, else camera sector; 1 = always camera sector
int g_neighbours = 1;  // camera-sector source: also show sectors one portal away
int g_dryRun = 0;      // 1 = collect and log, never write a flag
int g_diag = 0;
int g_diagMaxLines = 400;
int g_log = 0;  // 1 = write LA_IndoorCulling.log (Diag=1 implies it); 0 = no log file at all
std::vector<std::string> g_patterns;  // Mode=list: upper case base names, '*' at the end = prefix
const char* const kModeNames[] = {"alpha", "all", "list"};

HMODULE g_module = nullptr;

// printf into a fixed buffer, always terminated, truncating (sprintf_s would abort the process on overflow)
int Fmt(char* buf, size_t size, const char* fmt, ...) {
    if (!size) return 0;
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(buf, size, _TRUNCATE, fmt, args);
    va_end(args);
    return int(strlen(buf));
}
template <size_t N> int Fmt(char (&buf)[N], const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(buf, N, _TRUNCATE, fmt, args);
    va_end(args);
    return int(strlen(buf));
}

// ---- log ---------------------------------------------------------------------------------------
HANDLE g_logFile = INVALID_HANDLE_VALUE;
int g_logLines = 0;
int g_logDropped = 0;

bool OpenLog() {
    if (g_logFile != INVALID_HANDLE_VALUE) return true;
    wchar_t path[MAX_PATH];
    if (!g_module || !GetModuleFileNameW(g_module, path, MAX_PATH)) return false;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"LA_IndoorCulling.log");
    g_logFile = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return g_logFile != INVALID_HANDLE_VALUE;
}

void CloseLog() {
    if (g_logFile != INVALID_HANDLE_VALUE) CloseHandle(g_logFile);
    g_logFile = INVALID_HANDLE_VALUE;
}

// Lines go to LA_IndoorCulling.log only with Log=1 or Diag=1. force = load / world / summary lines (written with Log=1
// even after DiagMaxLines); error = a reason why the plugin stays off - always written, so a failed start leaves a
// log file even with the default Log=0.
void Log(const char* text, bool force = false, bool error = false) {
    if (error) force = true;
    if (!force && (!g_diag || g_logLines >= g_diagMaxLines)) {
        if (g_diag) ++g_logDropped;
        return;
    }
    ++g_logLines;
    if (!g_module) {  // test harness: stdout
        printf("  [log] %s\n", text);
        return;
    }
    if (!g_log && !g_diag && !error) return;  // Log=0 (default): no log file unless the plugin could not start
    if (!OpenLog()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[1400];
    const int n = Fmt(line, "%02d:%02d:%02d.%03d %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
    DWORD written = 0;
    if (n > 0) WriteFile(g_logFile, line, DWORD(n), &written, nullptr);
}

// ---- guarded memory access -----------------------------------------------------------------------
template <class T> bool Read(uint32_t address, T& out) {
    if (address < 0x10000) return false;
    __try {
        memcpy(&out, reinterpret_cast<const void*>(address), sizeof(T));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
uint32_t Ptr(uint32_t address) {
    uint32_t v = 0;
    return Read(address, v) ? v : 0;
}

bool SafeCopy(void* to, uint32_t from, size_t n) {
    __try {
        memcpy(to, reinterpret_cast<const void*>(from), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool AddRef(uint32_t obj) {
    __try {
        ++*reinterpret_cast<volatile int*>(obj + kObjRefCtr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// zSTRING text (data/length), bounded; "" on any problem
std::string ZString(uint32_t str) {
    uint32_t data = 0;
    int len = 0;
    if (!str || !Read(str + kStrData, data) || !Read(str + kStrLen, len) || !data || len <= 0 || len >= kMaxNameLen) return "";
    char buf[kMaxNameLen];
    if (!SafeCopy(buf, data, size_t(len))) return "";
    return std::string(buf, size_t(len));
}

// upper case, path and extension removed: "NW_CAVEWEBS_V201.3DS" -> "NW_CAVEWEBS_V201"
std::string BaseName(const std::string& name) {
    std::string s = name;
    const size_t slash = s.find_last_of("\\/");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    const size_t dot = s.find_last_of('.');
    if (dot != std::string::npos) s = s.substr(0, dot);
    for (char& c : s) c = char(toupper(static_cast<unsigned char>(c)));
    return s;
}

bool MatchesList(const std::string& base) {
    if (base.empty()) return false;
    for (const std::string& p : g_patterns) {
        if (!p.empty() && p.back() == '*') {
            if (base.compare(0, p.size() - 1, p, 0, p.size() - 1) == 0) return true;
        } else if (base == p) {
            return true;
        }
    }
    return false;
}

// the name zCVisual::GetVisualName would give, read without calling the engine:
// zCDecal::GetVisualName 0x00556B80 = name of material(+0x34)->texture(+0x34); others = the visual's object name
std::string VisualName(uint32_t visual) {
    if (!visual) return "";
    if (Ptr(visual) == kVtblDecal) {
        const uint32_t material = Ptr(visual + kDecalMaterial);
        const uint32_t texture = material ? Ptr(material + kMatTexture) : 0;
        return texture ? ZString(texture + kObjName) : "";
    }
    return ZString(visual + kObjName);
}

// sector of the vob's ground polygon (zCBspTree::GetSectorNameVobIsIn 0x00535180); 0 = outdoor / unknown
uint32_t VobSector(uint32_t vob) {
    const uint32_t poly = Ptr(vob + kVobGroundPoly);
    const uint32_t material = poly ? Ptr(poly + kPolyMaterial) : 0;
    return material ? Ptr(material + kMatSectorFront) : 0;
}

// ---- alpha detection (Mode=alpha) ---------------------------------------------------------------
// A material is "alpha" when it is alpha-blended (blend function 2..6: blend/add/sub/mul/mul2), when its colour is
// translucent (alpha byte < 255), or when its texture has an alpha channel (alpha-tested: zCTexture::HasAlpha).
enum AlphaWhy { kAlphaNone = 0, kAlphaFunc = 1, kAlphaColor = 2, kAlphaTexture = 4, kAlphaUnknown = 8 };
constexpr int kAlphaYes = kAlphaFunc | kAlphaColor | kAlphaTexture;
int MaterialAlpha(uint32_t mat) {
    if (!mat) return kAlphaNone;
    int why = kAlphaNone;
    int8_t func = 0;
    if (Read(mat + kMatAlphaFunc, func) && func >= 2 && func <= 6) why |= kAlphaFunc;
    uint8_t a = 255;
    if (Read(mat + kMatColorAlpha, a) && a < 255) why |= kAlphaColor;
    const uint32_t tex = Ptr(mat + kMatTexture);
    uint8_t tf = 0;
    if (tex && Read(tex + kTexFlags, tf) && (tf & kTexHasAlpha)) why |= kAlphaTexture;
    // the has-alpha bit is only known once the texture was cached in (zCTexture::InitValues clears it, CacheInNamed sets
    // it from the texture header): a texture that is not cached in yet and has no other reason = undecided
    uint8_t cache = 0;
    if (!why && tex && Read(tex + kResCacheState, cache) && (cache & 3) != kResCachedIn) why |= kAlphaUnknown;
    return why;
}

// visual types the plugin may touch (static mesh, decal); 0 = other (models, morph meshes, particles, ...)
enum VisualKind { kVisOther = 0, kVisDecal, kVisProgMesh, kVisMesh };
VisualKind KindOf(uint32_t visual) {
    switch (visual ? Ptr(visual) : 0) {
        case kVtblDecal: return kVisDecal;
        case kVtblProgMesh: return kVisProgMesh;
        case kVtblMesh: return kVisMesh;
        default: return kVisOther;
    }
}

// OR of MaterialAlpha over every material of the visual (bounded counts)
int VisualAlpha(uint32_t visual, VisualKind kind) {
    int why = kAlphaNone;
    if (kind == kVisDecal) return MaterialAlpha(Ptr(visual + kDecalMaterial));
    if (kind == kVisProgMesh) {
        int n = 0;
        const uint32_t subs = Ptr(visual + kProgSubMeshes);
        if (!subs || !Read(visual + kProgNumSubMeshes, n) || n <= 0 || n > kMaxSubMeshes) return kAlphaNone;
        for (int i = 0; i < n; ++i) why |= MaterialAlpha(Ptr(subs + uint32_t(i) * kSubMeshStride + kSubMeshMaterial));
        return why;
    }
    if (kind == kVisMesh) {
        int n = 0;
        const uint32_t polys = Ptr(visual + kMeshPolyList);
        if (!polys || !Read(visual + kMeshNumPolys, n) || n <= 0 || n > kMaxMeshPolys) return kAlphaNone;
        uint32_t last = 0;
        for (int i = 0; i < n; ++i) {
            const uint32_t poly = Ptr(polys + 4u * uint32_t(i));
            const uint32_t mat = poly ? Ptr(poly + kPolyMaterial) : 0;
            if (mat == last) continue;  // polygons of one material are usually consecutive
            last = mat;
            why |= MaterialAlpha(mat);
        }
    }
    return why;
}
// ---- tracked vobs ------------------------------------------------------------------------------
struct Entry {
    uint32_t vob;
    uint32_t sector;
    int sectorIndex;  // index in the world's sector array (per-frame visibility cache)
    uint8_t written;  // value of the show-visual bit we last wrote / saw
    bool managed;     // false after someone else changed the bit, after it moved, or when Mode=alpha decided "no"
    bool pending;     // Mode=alpha: textures not cached in yet - handled like alpha until a re-check decides it
    uint32_t visual;  // for the re-check
    float pos[3];     // position at collection time (a moved vob is left alone)
};
std::vector<Entry> g_vobs;
uint32_t g_world = 0;
uint32_t g_sectorsData = 0;
int g_numSectorsRaw = -1;  // sector count as read (a changed count = another world / reload)
int g_numSectors = 0;
bool g_needScan = true;
uint32_t g_frameBefore = 0;
bool g_active = false;     // render hook installed and checks passed (false again after FailSafe)
bool g_installed = false;  // patches were applied (summary at exit)

// statistics
long long g_frames = 0, g_framesEngine = 0, g_framesCamera = 0;
long long g_flagWrites = 0, g_scans = 0, g_saveRestores = 0, g_foreignChanges = 0, g_moved = 0, g_pendingYes = 0, g_pendingNo = 0;
size_t g_pendingCursor = 0, g_movedCursor = 0;
std::unordered_map<uint32_t, int> g_sectorIndex;  // sector pointer -> index in the world's sector array (built per scan)
int g_lastVisible = -1, g_lastSource = -1;
uint32_t g_lastCamSector = 0xFFFFFFFF;
long long g_frameTicks = 0, g_frameTicksMax = 0;  // per-frame update cost (QueryPerformanceCounter ticks)
std::vector<uint8_t> g_sectorState;               // per-frame sector visibility cache

using FnRelease = int(__thiscall*)(uint32_t obj);
using FnTraceRay = int(__thiscall*)(uint32_t tree, const float* start, const float* end, int flags, float* inters,
                                    uint32_t* poly, void* vobs);

FnTraceRay g_traceRay = reinterpret_cast<FnTraceRay>(kTraceRay);  // the test harness substitutes a fake

// ---- change channel (public ABI, include\la_ic_show_channel.h) -----------------------------------------
static_assert(sizeof(LA_IC_ShowEntry) == 8, "ABI 1 entry");
static_assert(offsetof(LA_IC_ShowChannel, state) == 0x10 && offsetof(LA_IC_ShowChannel, writeCount) == 0x18, "ABI 1 head");
static_assert(offsetof(LA_IC_ShowChannel, ring) == 0x40, "ABI 1 ring");
static_assert((LA_IC_CAPACITY & (LA_IC_CAPACITY - 1)) == 0, "capacity must be a power of two");
LA_IC_ShowChannel g_channel;  // zero-initialised (.bss, 64 KB not in the file); the head is set before DllMain runs
struct ChannelHead {
    ChannelHead() {
        g_channel.magic = LA_IC_MAGIC;
        g_channel.abi = LA_IC_ABI;
        g_channel.size = uint32_t(sizeof(LA_IC_ShowChannel));
        g_channel.capacity = LA_IC_CAPACITY;
    }
} g_channelHead;

// one writer: the game thread (render / save hooks, under g_lock); entry first, then the count (full barrier)
void Publish(uint32_t vob, uint8_t show) {
    LA_IC_ShowEntry& e = g_channel.ring[g_channel.writeCount & (LA_IC_CAPACITY - 1)];
    e.vob = vob;
    e.show = show & 1u;
    g_channel.frame = uint32_t(g_frames);
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(&g_channel.writeCount));
}
// every address published so far may become invalid (the held references are about to be dropped, or the plugin stops)
void InvalidateChannel() { InterlockedIncrement(reinterpret_cast<volatile LONG*>(&g_channel.generation)); }
void SetChannelState(bool active) {
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&g_channel.state),
                        LONG((active ? LA_IC_STATE_ACTIVE : 0u) | (g_dryRun ? LA_IC_STATE_DRYRUN : 0u)));
}

void ReleaseVob(uint32_t vob) {
    __try {
        reinterpret_cast<FnRelease>(kRelease)(vob);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// sets the bit only if it is still what we wrote last (else: foreign change -> leave the vob alone)
void SetShow(Entry& w, uint8_t show) {
    if (!w.managed || g_dryRun) return;
    uint8_t flags = 0;
    if (!Read(w.vob + kVobFlags, flags)) {
        w.managed = false;
        return;
    }
    if ((flags & kVobShowVisual) != w.written) {
        w.managed = false;
        ++g_foreignChanges;
        char line[160];
        Fmt(line, "vob %08lX: show-visual bit changed by someone else (now %d) - left alone from now on",
                  static_cast<unsigned long>(w.vob), flags & kVobShowVisual);
        Log(line);
        return;
    }
    if (w.written == show) return;
    __try {
        uint8_t* p = reinterpret_cast<uint8_t*>(w.vob + kVobFlags);
        *p = uint8_t((*p & ~kVobShowVisual) | show);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        w.managed = false;
        return;
    }
    w.written = show;
    ++g_flagWrites;
    Publish(w.vob, show);
}

// shows every vob we hid (before a save, at unload, before a rescan)
int RestoreAll() {
    int n = 0;
    for (Entry& w : g_vobs)
        if (w.managed && w.written == 0) {
            SetShow(w, 1);
            if (w.written == 1) ++n;
        }
    return n;
}

void ReleaseAll(bool restore) {
    if (restore) RestoreAll();
    if (!g_vobs.empty()) InvalidateChannel();  // before a reference is dropped: readers resync
    for (const Entry& w : g_vobs) ReleaseVob(w.vob);
    g_vobs.clear();
}

std::string SectorName(uint32_t sector) { return sector ? ZString(sector + kSectorName) : std::string("(outdoor)"); }

// index of the sector in this world's sector array; -1 = not a sector of this world (never trusted)
int SectorIndex(uint32_t sector) {
    const auto it = sector ? g_sectorIndex.find(sector) : g_sectorIndex.end();
    return it == g_sectorIndex.end() ? -1 : it->second;
}
void BuildSectorIndex() {
    g_sectorIndex.clear();
    for (int i = 0; i < g_numSectors; ++i)
        if (const uint32_t s = Ptr(g_sectorsData + 4u * uint32_t(i))) g_sectorIndex.emplace(s, i);
}
bool SectorInTree(uint32_t sector) { return SectorIndex(sector) >= 0; }

bool CallTraceRay(uint32_t tree, const float* start, const float* end, float* hit, uint32_t* poly, bool* fault = nullptr) {
    __try {
        return g_traceRay(tree, start, end, kCamRayFlags, hit, poly, nullptr) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *poly = 0;
        if (fault) *fault = true;
        return false;
    }
}

// diag: first static polygon straight above the vob's bbox centre; reports how far the bbox top reaches past it
void MeasureAbove(uint32_t tree, uint32_t vob, char* out, size_t outSize) {
    float mn[3], mx[3];
    if (!Read(vob + kVobBBoxMin, mn) || !Read(vob + kVobBBoxMax, mx)) {
        strcpy_s(out, outSize, "bbox unreadable");
        return;
    }
    const float c[3] = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
    // the room ceiling: first surface straight up from the bbox centre
    float firstY = 0;
    bool haveFirst = false;
    std::string firstMat = "?";
    {
        const float e[3] = {c[0], c[1] + 20000.0f, c[2]};
        float hit[3] = {};
        uint32_t poly = 0;
        if (CallTraceRay(tree, c, e, hit, &poly) && poly && hit[1] > c[1]) {
            haveFirst = true;
            firstY = hit[1];
            const uint32_t mat = Ptr(poly + kPolyMaterial);
            if (mat) firstMat = ZString(mat + kObjName);
        }
    }
    // the outdoor ground above it, seen from above: march down from 30 m above the bbox through at most 8 surfaces and
    // keep the lowest outdoor (non-room) one that is still above the bbox centre (roofs above it come first)
    float from[3] = {c[0], mx[1] + 3000.0f, c[2]};
    float groundY = 0;
    bool haveGround = false;
    for (int k = 0; k < 8; ++k) {
        const float e[3] = {from[0], c[1], from[2]};
        float hit[3] = {};
        uint32_t poly = 0;
        if (!CallTraceRay(tree, from, e, hit, &poly) || !poly || !(hit[1] < from[1]) || !(hit[1] > c[1])) break;
        uint8_t pf = 0;
        Read(poly + kPolyFlags, pf);
        if (!(pf & kPolyFlagSector)) {
            haveGround = true;
            groundY = hit[1];
        }
        from[1] = hit[1] - 1.0f;
    }
    char a[160] = "no surface above", b[160] = "no outdoor surface above";
    if (haveFirst) Fmt(a, "room ceiling y %.0f ('%s')", firstY, firstMat.c_str());
    if (haveGround)
        Fmt(b, "outdoor ground above y %.0f: bbox top %s it by %.0f cm", groundY, mx[1] > groundY ? "ABOVE" : "below",
                  mx[1] > groundY ? mx[1] - groundY : groundY - mx[1]);
    Fmt(out, outSize, "centre %.0f %.0f %.0f, bbox x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f, %s, %s", c[0], c[1], c[2], mn[0], mx[0], mn[1],
              mx[1], mn[2], mx[2], a, b);
}
struct ScanStats {
    int nodes = 0, inSector = 0, notPlainVob = 0, physics = 0, movingParent = 0, visualType = 0, notAlpha = 0, notListed = 0;
    int hiddenAlready = 0, badSector = 0, staticBit = 0, aboveCount = 0, vobLines = 0, pending = 0, listed = 0;
    int whyFunc = 0, whyColor = 0, whyTexture = 0, decals = 0, progMeshes = 0, meshes = 0;
};

// decides whether a vob of the vob tree is collected; parentOk = every ancestor is static decoration / world mesh
bool Consider(uint32_t world, uint32_t tree, uint32_t vob, bool parentOk, ScanStats& s) {
    const uint32_t sector = VobSector(vob);
    if (!sector) return false;  // outdoors: the engine draws it from the outdoor leaves anyway - not ours to touch
    ++s.inSector;
    if (Ptr(vob) != kVtblVob) {  // NPCs, items, mobs, lights, triggers, movers, sounds, ... (every subclass)
        ++s.notPlainVob;
        return false;
    }
    uint8_t flags = 0;
    if (!Read(vob + kVobFlags, flags)) return false;
    if (flags & kVobPhysics) {
        ++s.physics;
        return false;
    }
    if (!parentOk) {  // child of something that can move (mob, mover, NPC, ...)
        ++s.movingParent;
        return false;
    }
    const uint32_t visual = Ptr(vob + kVobVisual);
    const VisualKind kind = KindOf(visual);
    if (kind == kVisOther) {  // no visual, models, morph meshes, particle effects, ...
        ++s.visualType;
        return false;
    }
    std::string name;
    if (g_mode == 2) {
        name = BaseName(VisualName(visual));
        if (!MatchesList(name)) {
            ++s.notListed;
            return false;
        }
    }
    bool pending = false;
    if (g_mode == 0 && kind != kVisDecal) {  // decals are always included (hanging / painted-on decoration)
        const int why = VisualAlpha(visual, kind);
        if (!(why & kAlphaYes)) {
            if (!(why & kAlphaUnknown)) {
                ++s.notAlpha;
                return false;
            }
            pending = true;  // decided once its textures are cached in
            ++s.pending;
        }
        if (why & kAlphaFunc) ++s.whyFunc;
        if (why & kAlphaColor) ++s.whyColor;
        if (why & kAlphaTexture) ++s.whyTexture;
    }
    const int index = SectorIndex(sector);
    if (index < 0) {  // never trust a sector pointer that is not in this world's sector list
        ++s.badSector;
        return false;
    }
    if (!(flags & kVobShowVisual)) {  // hidden by the world / a script: not ours
        ++s.hiddenAlready;
        return false;
    }
    float m[16];
    if (!Read(vob + kVobTrafo, m)) return false;
    if (!AddRef(vob)) return false;  // hold the vob (zCObject reference count)
    g_vobs.push_back({vob, sector, index, 1, true, pending, visual, {m[3], m[7], m[11]}});
    if (flags & kVobStatic) ++s.staticBit;
    if (g_mode != 2 && g_log && MatchesList(BaseName(VisualName(visual)))) ++s.listed;  // log only: cobweb names covered
    ++(kind == kVisDecal ? s.decals : kind == kVisProgMesh ? s.progMeshes : s.meshes);
    if (g_diag && g_logLines < g_diagMaxLines && s.vobLines < kMaxVobDiagLines) {  // keep room for the frame lines
        ++s.vobLines;
        char m[500], line[1000];
        MeasureAbove(tree, vob, m, sizeof m);
        if (strstr(m, "top ABOVE")) ++s.aboveCount;
        if (name.empty()) name = BaseName(VisualName(visual));
        Fmt(line, "vob %08lX '%s' sector '%s': %s", static_cast<unsigned long>(vob), name.c_str(), SectorName(sector).c_str(), m);
        Log(line);
    }
    (void)world;
    return true;
}

void Scan(uint32_t world, uint32_t tree) {
    ReleaseAll(true);
    ++g_scans;
    LARGE_INTEGER q0, q1, qf;
    QueryPerformanceCounter(&q0);
    g_lastVisible = -1;
    g_lastCamSector = 0xFFFFFFFF;
    g_sectorsData = Ptr(tree + kBspSectors);
    g_numSectors = 0;
    Read(tree + kBspNumSectors, g_numSectors);
    g_numSectorsRaw = g_numSectors;
    if (g_numSectors < 0 || g_numSectors > kMaxSectors || !g_sectorsData) g_numSectors = 0;
    BuildSectorIndex();
    g_pendingCursor = g_movedCursor = 0;

    ScanStats s;
    struct Item {
        uint32_t node;
        bool parentOk;
    };
    std::vector<Item> stack;
    const uint32_t root = world + kWorldVobTree;
    if (uint32_t c = Ptr(root + kTreeFirstChild)) stack.push_back({c, true});
    while (!stack.empty() && s.nodes < kMaxVobNodes && stack.size() < size_t(kMaxVobNodes)) {
        const Item it = stack.back();
        stack.pop_back();
        ++s.nodes;
        const uint32_t vob = Ptr(it.node + kTreeData);
        bool selfStatic = false;
        if (vob) {
            const uint32_t vt = Ptr(vob);
            uint8_t flags = 0;
            Read(vob + kVobFlags, flags);
            selfStatic = (vt == kVtblVob && !(flags & kVobPhysics)) || vt == kVtblLevelCompo;
            if (Ptr(vob + kVobHomeWorld) == world) Consider(world, tree, vob, it.parentOk, s);
        }
        if (const uint32_t next = Ptr(it.node + kTreeNext)) stack.push_back({next, it.parentOk});
        if (const uint32_t child = Ptr(it.node + kTreeFirstChild)) stack.push_back({child, it.parentOk && selfStatic});
    }
    QueryPerformanceCounter(&q1);
    QueryPerformanceFrequency(&qf);
    const double ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart ? qf.QuadPart : 1);
    // per sector counts
    std::vector<std::pair<uint32_t, int>> per;
    for (const Entry& w : g_vobs) {
        bool found = false;
        for (auto& p : per)
            if (p.first == w.sector) {
                ++p.second;
                found = true;
            }
        if (!found) per.push_back({w.sector, 1});
    }
    std::string sectors;
    for (const auto& p : per) {
        if (sectors.size() > 400) {
            sectors += " ...";
            break;
        }
        sectors += " '" + SectorName(p.first) + "' " + std::to_string(p.second);
    }
    char line[1400];
    Fmt(line, "scan #%lld (%.1f ms, Mode=%s): %d vobs walked, %d in indoor sectors; collected %d (%d decals, %d prog meshes, %d meshes; "
              "%d with the static bit) in %d of %d sectors; skipped: %d not plain zCVob (NPC/item/mob/light/...), %d physics, %d moving parent, "
              "%d visual type, %d not alpha, %d not listed, %d already hidden, %d bad sector; alpha reasons of the meshes (decals are always included): blend %d, colour %d, texture %d; %d undecided (textures not loaded yet); %d with a Visuals name%s%s",
          g_scans, ms, kModeNames[g_mode], s.nodes, s.inSector, int(g_vobs.size()), s.decals, s.progMeshes, s.meshes, s.staticBit, int(per.size()),
          g_numSectors, s.notPlainVob, s.physics, s.movingParent, s.visualType, s.notAlpha, s.notListed, s.hiddenAlready, s.badSector, s.whyFunc,
          s.whyColor, s.whyTexture, s.pending, s.listed, g_diag ? ("; bbox top above the outdoor ground: " + std::to_string(s.aboveCount)).c_str() : "",
          per.empty() ? "" : ("; per sector:" + sectors).c_str());
    Log(line, true);
}
// sector of the camera, as zCBspTree::Render 0x00530681..0x0053073B decides it (outdoor world)
// returns false when the camera / ray is unavailable (unknown: the caller then hides nothing); sector 0 = outdoors
bool CameraSector(uint32_t tree, uint32_t& sectorOut) {
    sectorOut = 0;
    const uint32_t cam = Ptr(kActiveCam);
    const uint32_t camVob = cam ? Ptr(cam + kCamVob) : 0;
    float m[16];
    if (!camVob || !Read(camVob + kVobTrafo, m)) return false;
    for (int i : {3, 7, 11})
        if (!(m[i] > -1.0e9f && m[i] < 1.0e9f)) return false;  // NaN / garbage position
    float depth = 50000.0f;
    Read(kRayDepth, depth);
    const float start[3] = {m[3], m[7], m[11]};
    const float end[3] = {m[3], m[7] - depth, m[11]};
    float hit[3] = {};
    uint32_t poly = 0;
    bool fault = false;
    if (!CallTraceRay(tree, start, end, hit, &poly, &fault) || !poly) return !fault;
    uint8_t pf = 0;
    if (!Read(poly + kPolyFlags, pf) || !(pf & kPolyFlagSector)) return true;
    const uint32_t mat = Ptr(poly + kPolyMaterial);
    const uint32_t sector = mat ? Ptr(mat + kMatSectorFront) : 0;
    sectorOut = sector && SectorInTree(sector) ? sector : 0;
    return true;
}

bool Neighbour(uint32_t a, uint32_t b) {
    int n = 0;
    if (!Read(a + kSectorNumPortals, n) || n <= 0 || n > kMaxPortals) return false;
    const uint32_t polys = Ptr(a + kSectorPortals);
    for (int i = 0; polys && i < n; ++i) {
        const uint32_t poly = Ptr(polys + 4u * uint32_t(i));
        const uint32_t mat = poly ? Ptr(poly + kPolyMaterial) : 0;
        if (mat && (Ptr(mat + kMatSectorFront) == b || Ptr(mat + kMatSectorBack) == b)) return true;
    }
    return false;
}

uint32_t GameWorld() {
    const uint32_t game = Ptr(kOGame);
    return game ? Ptr(game + kGameWorld) : 0;
}

// the hooks run on the game thread; the lock only protects against an unload from another thread
struct Lock {
    CRITICAL_SECTION cs;
    Lock() { InitializeCriticalSection(&cs); }
    ~Lock() { DeleteCriticalSection(&cs); }
} g_lock;
struct Guard {
    Guard() { EnterCriticalSection(&g_lock.cs); }
    ~Guard() { LeaveCriticalSection(&g_lock.cs); }
};

void OnBeforeImpl(uint32_t tree) { Read(tree + kBspFrame, g_frameBefore); }

// Mode=alpha: re-check a slice of the undecided vobs (their textures may have been cached in since)
void CheckPending() {
    if (g_vobs.empty()) return;
    for (int k = 0; k < kPendingPerFrame && k < int(g_vobs.size()); ++k) {
        if (g_pendingCursor >= g_vobs.size()) g_pendingCursor = 0;
        Entry& w = g_vobs[g_pendingCursor++];
        if (!w.pending) continue;
        if (Ptr(w.vob + kVobVisual) != w.visual) {  // visual swapped (script): the old one may be gone - leave the vob alone
            if (w.managed && w.written == 0) SetShow(w, 1);
            w.pending = false;
            w.managed = false;
            continue;
        }
        const int why = VisualAlpha(w.visual, KindOf(w.visual));
        if (why & kAlphaYes) {
            w.pending = false;  // alpha: stays collected
            ++g_pendingYes;
        } else if (!(why & kAlphaUnknown)) {
            // opaque after all: shown again (if hidden - which the original renderer does too while its room is not
            // visible) and left alone from now on
            if (w.managed && w.written == 0) SetShow(w, 1);
            w.pending = false;
            w.managed = false;
            ++g_pendingNo;
        }
    }
}

// Rolling check of a slice of the collected vobs per frame (the full list every few frames, not every frame):
//  - a vob that left the world (savegame load, level change: the whole vob tree goes at once) -> returns false = rescan;
//  - someone else changed the show-visual bit -> left alone (SetShow also checks right before every write);
//  - a vob that moved (script, mod) keeps a stale sector -> shown again and left alone.
bool CheckSlice(uint32_t world) {
    for (int k = 0; k < kMovedPerFrame && k < int(g_vobs.size()); ++k) {
        if (g_movedCursor >= g_vobs.size()) g_movedCursor = 0;
        Entry& w = g_vobs[g_movedCursor++];
        if (Ptr(w.vob + kVobTreeNode) == 0 || Ptr(w.vob + kVobHomeWorld) != world) return false;
        if (!w.managed) continue;
        uint8_t flags = 0;
        if (Read(w.vob + kVobFlags, flags) && (flags & kVobShowVisual) != w.written) {
            SetShow(w, w.written);  // detects and logs the foreign change, marks the vob unmanaged
            continue;
        }
        float m[16];
        const bool ok = Read(w.vob + kVobTrafo, m);
        const float dx = ok ? m[3] - w.pos[0] : 1e9f, dy = ok ? m[7] - w.pos[1] : 0.0f, dz = ok ? m[11] - w.pos[2] : 0.0f;
        if (!(dx * dx + dy * dy + dz * dz <= 1.0f)) {  // > 1 cm, or unreadable / NaN
            if (w.written == 0) SetShow(w, 1);
            w.managed = false;
            ++g_moved;
            char line[160];
            Fmt(line, "vob %08lX moved - shown again and left alone from now on", static_cast<unsigned long>(w.vob));
            Log(line);
        }
    }
    return true;
}

void OnAfterImpl(uint32_t tree) {
    if (!g_active) return;
    if (!tree) return;
    const uint32_t world = tree - kWorldBsp;
    if (world != GameWorld()) return;  // inventory item views and other worlds
    uint32_t frameAfter = 0;
    Read(tree + kBspFrame, frameAfter);
    const bool engineRan = frameAfter != g_frameBefore;

    int numSectorsNow = -1;
    Read(tree + kBspNumSectors, numSectorsNow);
    if (world != g_world || Ptr(tree + kBspSectors) != g_sectorsData || numSectorsNow != g_numSectorsRaw) {
        if (g_world == world) Log("sector list changed - collecting again");
        else if (g_world) Log("world changed - collecting again");
        ReleaseAll(true);
        g_world = world;
        g_needScan = true;
    }
    // only the outdoor world mode has indoor sectors to hide: elsewhere hold nothing and hide nothing
    int mode = 0;
    if (!Read(tree + kBspMode, mode) || mode != 1) {
        if (!g_vobs.empty()) ReleaseAll(true);
        g_sectorsData = Ptr(tree + kBspSectors);  // remembered, so this branch does not count as "world changed" every frame
        g_numSectorsRaw = numSectorsNow;
        g_needScan = true;
        return;
    }
    // a vob that left the world (savegame load, level change) drops out of the global vob tree: start over
    if (!g_vobs.empty() && !CheckSlice(world)) {
        Log("a collected vob left the world - collecting again");
        ReleaseAll(true);  // the held references keep every collected vob readable; the others stay in the world
        g_needScan = true;
    }
    if (g_needScan) {
        g_needScan = false;
        Scan(world, tree);
    }
    if (g_vobs.empty() || g_numSectors <= 0) return;

    ++g_frames;
    LARGE_INTEGER qStart, qEnd;
    QueryPerformanceCounter(&qStart);
    CheckPending();
    // the engine's sector pass counts only when it really ran this frame: the counter advanced AND bspFrameCtr holds
    // the counter value of this pass (zCBspTree::Render copies +0x88 there first); else the camera-sector rule
    uint32_t engineFrame = 0;
    Read(kBspFrameCtr, engineFrame);
    const bool useEngine = g_source == 0 && engineRan && engineFrame == g_frameBefore && engineFrame != 0;
    uint32_t camSector = 0;
    bool camKnown = true;
    if (useEngine) {
        ++g_framesEngine;
    } else {
        ++g_framesCamera;
        camKnown = CameraSector(tree, camSector);
    }
    // one visibility decision per sector and frame (cache), then one flag compare per collected vob
    g_sectorState.assign(size_t(g_numSectors), 0);  // 0 = not decided, 1 = hidden, 2 = visible
    int visible = 0;
    for (Entry& w : g_vobs) {
        if (w.sectorIndex < 0 || w.sectorIndex >= g_numSectors) continue;  // cannot happen (Scan); never index out of range
        uint8_t& st = g_sectorState[size_t(w.sectorIndex)];
        if (!st) {
            bool show;
            if (useEngine) {
                uint32_t activated = 0;
                show = Read(w.sector + kSectorActivated, activated) && activated == engineFrame;
            } else {
                show = !camKnown || (camSector && (w.sector == camSector || (g_neighbours && Neighbour(camSector, w.sector))));
            }
            st = show ? 2 : 1;
        }
        const bool show = st == 2;
        if (show) ++visible;
        // reads / writes only on a change; a foreign flip while nothing is to be written is found by CheckSlice (rolling)
        // or right before the next write by SetShow - nothing is ever written over it
        if (w.written != uint8_t(show) && w.managed) SetShow(w, show ? 1 : 0);
    }
    QueryPerformanceCounter(&qEnd);
    const long long ticks = qEnd.QuadPart - qStart.QuadPart;
    g_frameTicks += ticks;
    if (ticks > g_frameTicksMax) g_frameTicksMax = ticks;
    if (g_diag && (visible != g_lastVisible || int(useEngine) != g_lastSource || (!useEngine && camSector != g_lastCamSector))) {
        char line[400];
        const std::string cam = useEngine ? std::string() : " '" + SectorName(camSector) + "'";
        Fmt(line, "frame %lld: source %s%s, %d of %d collected vobs visible%s", g_frames,
                  useEngine ? "engine sector pass" : "camera sector", cam.c_str(), visible, int(g_vobs.size()),
                  g_dryRun ? " (DryRun: nothing written)" : "");
        Log(line);
        g_lastVisible = visible;
        g_lastSource = int(useEngine);
        g_lastCamSector = camSector;
    }
}

void OnBeforeSaveImpl() {
    if (!g_active) return;
    const int n = RestoreAll();
    ++g_saveRestores;
    char line[160];
    Fmt(line, "savegame: %d hidden vobs shown again before writing (nothing of the plugin is saved)", n);
    Log(line);
    g_lastVisible = -1;  // the next frame sets them again
}

// Any exception (C++ or SEH, /EHa) inside a hook must never unwind into the engine through the naked stubs:
// the plugin switches itself off and shows everything again.
void FailSafe(const char* where) {
    g_active = false;
    try {
        RestoreAll();
    } catch (...) {
    }
    SetChannelState(false);
    InvalidateChannel();
    char line[160];
    Fmt(line, "LA_IndoorCulling: exception in %s - plugin switched off, everything shown again", where);
    Log(line, true, true);
}
void __cdecl OnBeforeBspRender(uint32_t tree) {
    Guard guard;
    try {
        OnBeforeImpl(tree);
    } catch (...) {
        FailSafe("render (before)");
    }
}
void __cdecl OnAfterBspRender(uint32_t tree) {
    Guard guard;
    try {
        OnAfterImpl(tree);
    } catch (...) {
        FailSafe("render (after)");
    }
}
void __cdecl OnBeforeSave() {
    Guard guard;
    try {
        OnBeforeSaveImpl();
    } catch (...) {
        FailSafe("savegame");
    }
}
uint32_t g_origBspRender = kBspRender;
uint32_t g_saveBack = kWriteSaveBack;

// at zCWorld::Render 0x00621830 (replaces "call zCBspTree::Render"); ecx = tree
__declspec(naked) void StubRender() {
    __asm {
        pushad
        push ecx
        call OnBeforeBspRender
        add esp, 4
        popad
        push ecx
        call dword ptr [g_origBspRender]
        pop ecx
        pushad
        push ecx
        call OnAfterBspRender
        add esp, 4
        popad
        ret
    }
}

// at oCGame::WriteSavegame 0x006C5250 (replaces "mov eax,fs:[0]")
__declspec(naked) void StubSave() {
    __asm {
        pushad
        pushfd
        call OnBeforeSave
        popfd
        popad
        mov eax, dword ptr fs:[0]
        jmp dword ptr [g_saveBack]
    }
}

// ---- code check --------------------------------------------------------------------------------
struct CodeRange {
    uint32_t begin;
    uint32_t end;
    const char* what;
};
// Only the bytes whose behaviour the plugin relies on. Function entries are left out (renderer replacements detour
// zCBspTree::Render / zCWorld::Render there); so are the portal distance constants other patches change and the call at
// 0x0053069D (zMAT4::GetTranslation of the camera vob), which camera plugins redirect.
constexpr CodeRange kRanges[] = {
    {0x0052E4E8, 0x0052E536, "AddVobsToRenderListOutdoor: indoor-sector vob skipped, show-visual bit"},
    {0x00535180, 0x00535199, "GetSectorNameVobIsIn: vob +0xBC -> poly +0x18 -> material +0x44"},
    {0x00530681, 0x0053069D, "zCBspTree::Render: camera ray starts at the camera vob"},
    {0x005306A2, 0x0053073B, "zCBspTree::Render: camera ray 50000 down, flags 0x60, sector of the hit polygon"},
    {0x005346F9, 0x00534726, "ActivateSectorRec: sector +0x3C = bspFrameCtr"},
    {0x00530A8C, 0x00530AB8, "zCBspTree::Render: frame counter +0x88 + 1"},
    {0x00532550, 0x00532566, "zCBspTree::TraceRay entry"},
    {0x005327C1, 0x005327C4, "zCBspTree::TraceRay ret 0x18"},
    {0x0040C310, 0x0040C328, "zCObject::Release"},
    {0x00556B80, 0x00556B87, "zCDecal::GetVisualName: material +0x34 -> texture +0x34"},
    {0x0062181E, 0x00621835, "zCWorld::Render: call zCBspTree::Render with ecx = world + 0x1AC"},
    {0x0042A515, 0x0042A51B, "mov ecx,[ogame 0x00AB0884]"},
    {0x005565A6, 0x005565AC, "zCDecal constructor: store vtable 0x00832084"},
    {0x005F3410, 0x005F3419, "zCTexture::HasAlpha: bit 0 of [this+0x34] (texture +0x54 subobject = texture +0x88)"},
    {0x005FE26B, 0x005FE271, "zCVob constructor: store vtable 0x0083997C"},
    {0x005C6B5A, 0x005C6B60, "zCProgMeshProto constructor: store vtable 0x008329CC"},
    {0x00566E70, 0x00566E76, "zCMesh constructor: store vtable 0x008322BC"},
    {0x006052AE, 0x006052B4, "zCVobLevelCompo constructor: store vtable 0x00839904"},
    {0x0061D190, 0x0061D1A7, "zCVob::SetPhysicsEnabled: +0x104 bit 3, refused when bit 4 (static) is set"},
    {0x006CFFB0, 0x006CFFCD, "zCVob::SetStaticVob: +0x104 bit 4"},
    {0x00534ECC, 0x00534ED0, "ActivateSectorRecIndoor: material +0x74 (alpha blend function) = 2"},
    {0x00534EDA, 0x00534EDD, "ActivateSectorRecIndoor: material +0x3B (colour alpha byte)"},
    {0x005C9CD7, 0x005C9D21, "zCProgMeshProto::RenderStatic: submesh count +0xA8, array +0xA4, stride 0x58"},
    {0x0056543D, 0x00565440, "zCMaterial::Archive: texture +0x34"},
    {0x005672EF, 0x00567310, "zCMesh::DeleteAll: polygon count +0x34, polygon list +0x44"},
    {0x005C6A70, 0x005C6AA0, "zCSubMesh destructor: releases the material at +0x00"},
    {0x00530AC7, 0x00530AC8, "zCBspTree::Render: plain ret (StubRender keeps the stack)"},
    {0x005C4A53, 0x005C4A5C, "zCResource::CacheIn: cache state = [+0x4C] & 3, 3 = cached in"},
    {0x005F737A, 0x005F739B, "zCTexture::CacheInNamed: has-alpha bit +0x88 = texture info alpha bits > 0"},
};
constexpr int kNumRanges = int(sizeof(kRanges) / sizeof(kRanges[0]));
// FNV-1a per range, Steam Gothic2.exe 2.6 fix (test\harness.cpp "fingerprint" prints these)
constexpr uint32_t kExpected[kNumRanges] = {
    0x2866BFFCu, 0x723CB5E8u, 0x011223B6u, 0x56666A98u,0xE20A59BAu, 0x14FE26DEu,
    0xDDBA5D4Bu, 0x2BB35FE5u, 0x31D65254u, 0xD4B3DB94u, 0xE5B707A8u, 0x4157F87Au, 0x8F4EB57Fu,
    0xC4120A2Eu, 0x9E155094u, 0x115B2BB4u, 0xAAE2A3A9u, 0x18F2420Cu, 0x5338F6C6u, 0x6469ED91u, 0x3CAF5BCDu,
    0xE826677Cu, 0x71F69AA5u, 0xCADC22F9u, 0x9681BFACu, 0x752E4D3Fu, 0x460B3072u, 0xC7AE1CDDu, 0x00924154u,
};

template <class T> T& Ref(uint32_t address) { return *reinterpret_cast<T*>(address); }

uint32_t RangeHash(const CodeRange& r) {
    uint32_t hash = 2166136261u;
    __try {
        for (uint32_t va = r.begin; va < r.end; ++va) hash = (hash ^ Ref<uint8_t>(va)) * 16777619u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return hash;
}

uint32_t ExeFileSize() {
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return 0;
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    const DWORD size = GetFileSize(file, nullptr);
    CloseHandle(file);
    return size == INVALID_FILE_SIZE ? 0 : size;
}

// ---- ini ---------------------------------------------------------------------------------------
bool IniPath(wchar_t* path, bool besideDll) {
    HMODULE module = besideDll ? g_module : nullptr;
    if (!GetModuleFileNameW(module, path, MAX_PATH)) return false;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"LA_IndoorCulling.ini");
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

// Switch words (any case, a comment may follow): no/off/false = 0, yes/on/true = 1; anything else = -1.
int SwitchWord(const wchar_t* s) {
    wchar_t w[8] = {};
    int n = 0;
    while (*s == L' ' || *s == L'\t') ++s;
    for (; *s && *s != L' ' && *s != L'\t' && *s != L';'; ++s) {
        if (n == 7) return -1;
        w[n++] = (*s >= L'A' && *s <= L'Z') ? wchar_t(*s + 32) : *s;
    }
    static const wchar_t* const kOn[] = {L"yes", L"on", L"true"};
    static const wchar_t* const kOff[] = {L"no", L"off", L"false"};
    for (const wchar_t* t : kOn)
        if (!wcscmp(w, t)) return 1;
    for (const wchar_t* f : kOff)
        if (!wcscmp(w, f)) return 0;
    return -1;
}
int ReadInt(const wchar_t* ini, const wchar_t* key, int def, int lo, int hi) {
    wchar_t text[16];  // GetPrivateProfileInt reads a word as 0: "Enabled=yes" would switch the plugin off
    GetPrivateProfileStringW(L"LA_INDOORCULLING", key, L"", text, 16, ini);
    const int word = lo == 0 ? SwitchWord(text) : -1;  // a count takes "off", but no "on"
    if (word == 0 || (word == 1 && hi <= 2)) return word;
    if (text[0] < L'0' || text[0] > L'9') return def;
    const int v = int(GetPrivateProfileIntW(L"LA_INDOORCULLING", key, def, ini));
    return (v < lo || v > hi) ? def : v;
}

const char* kDefaultVisuals = "NW_CAVEWEBS_V201,NW_MISC_SPIDERWEBS_01,DECAL_MISC_SPIDERWEBHANG,OWDISPIDERWEB*";

void SetPatterns(const char* list) {
    g_patterns.clear();
    std::string cur;
    for (const char* p = list;; ++p) {
        if (*p == ',' || *p == ';' || *p == '\0') {
            size_t a = 0, b = cur.size();
            while (a < b && isspace(static_cast<unsigned char>(cur[a]))) ++a;
            while (b > a && isspace(static_cast<unsigned char>(cur[b - 1]))) --b;
            std::string item = cur.substr(a, b - a);
            const bool star = !item.empty() && item.back() == '*';
            if (star) item.pop_back();
            if (star) {  // prefix: keep every character (a '.' is part of the prefix), only path and case are normalised
                const size_t slash = item.find_last_of("\\/");
                if (slash != std::string::npos) item = item.substr(slash + 1);
                for (char& c : item) c = char(toupper(static_cast<unsigned char>(c)));
            } else {
                item = BaseName(item);  // drops an extension, upper case
            }
            if (!item.empty()) g_patterns.push_back(star ? item + "*" : item);
            cur.clear();
            if (*p == '\0') break;
        } else {
            cur += *p;
        }
    }
}

void LoadConfig() {
    SetPatterns(kDefaultVisuals);
    wchar_t ini[MAX_PATH];
    if (!(g_module && IniPath(ini, true)) && !IniPath(ini, false)) return;  // defaults
    g_enabled = ReadInt(ini, L"Enabled", 1, 0, 1);
    g_source = ReadInt(ini, L"Source", 0, 0, 1);
    g_neighbours = ReadInt(ini, L"NeighbourSectors", 1, 0, 1);
    g_dryRun = ReadInt(ini, L"DryRun", 0, 0, 1);
    g_diag = ReadInt(ini, L"Diag", 0, 0, 1);
    g_diagMaxLines = ReadInt(ini, L"DiagMaxLines", 400, 1, 100000);
    g_log = ReadInt(ini, L"Log", 0, 0, 1);
    wchar_t mode[32] = {};
    GetPrivateProfileStringW(L"LA_INDOORCULLING", L"Mode", L"alpha", mode, 32, ini);
    for (wchar_t* c = mode; *c; ++c) *c = wchar_t(towlower(*c));
    g_mode = wcscmp(mode, L"all") == 0 ? 1 : wcscmp(mode, L"list") == 0 ? 2 : 0;  // anything else = alpha (default)
    g_modeInvalid = g_mode == 0 && wcscmp(mode, L"alpha") != 0;
    wchar_t wlist[2048] = {};
    GetPrivateProfileStringW(L"LA_INDOORCULLING", L"Visuals", L"", wlist, 2048, ini);
    if (wlist[0]) {
        char list[4200] = {};  // 2047 wide characters need at most 2 bytes each
        if (WideCharToMultiByte(CP_ACP, 0, wlist, -1, list, int(sizeof list) - 1, nullptr, nullptr) > 0) {
            list[sizeof list - 1] = 0;
            SetPatterns(list);
        }
    }
}

// ---- patching ----------------------------------------------------------------------------------
bool Write(uint32_t address, const void* bytes, size_t size) {
    void* p = reinterpret_cast<void*>(address);
    DWORD old = 0;
    if (!VirtualProtect(p, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(p, bytes, size);
    DWORD ignored = 0;
    VirtualProtect(p, size, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), p, size);
    return true;
}

struct PatchDef {
    uint32_t address;
    uint8_t size;
    uint8_t opcode;  // 0xE8 call / 0xE9 jmp
    uint8_t original[8];
    const void* target;
    const char* what;
};

const PatchDef kPatches[] = {
    {kRenderCall, 5, 0xE8, {0xE8, 0x4B, 0xE8, 0xF0, 0xFF}, reinterpret_cast<const void*>(&StubRender), "zCWorld::Render call site"},
    {kWriteSave, 6, 0xE9, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}, reinterpret_cast<const void*>(&StubSave), "oCGame::WriteSavegame entry"},
};

struct Applied {
    uint32_t address;
    uint8_t size;
    uint8_t saved[8];
};
std::vector<Applied> g_applied;

void Remove() {
    for (auto it = g_applied.rbegin(); it != g_applied.rend(); ++it) Write(it->address, it->saved, it->size);
    g_applied.clear();
    g_active = false;
}

bool ApplyAll() {
    for (const PatchDef& d : kPatches) {
        if (memcmp(reinterpret_cast<const void*>(d.address), d.original, d.size) != 0) {
            char line[260];
            const uint8_t* b = reinterpret_cast<const uint8_t*>(d.address);
            Fmt(line, "%s 0x%08lX: bytes differ (%02X %02X %02X %02X %02X ...; another patch?) - plugin off", d.what,
                      static_cast<unsigned long>(d.address), b[0], b[1], b[2], b[3], b[4]);
            Log(line, true, true);
            return false;
        }
    }
    for (const PatchDef& d : kPatches) {
        Applied a{d.address, d.size, {}};
        memcpy(a.saved, reinterpret_cast<const void*>(d.address), d.size);
        uint8_t bytes[8];
        memset(bytes, 0x90, sizeof bytes);
        bytes[0] = d.opcode;
        const int32_t rel = int32_t(reinterpret_cast<uintptr_t>(d.target)) - int32_t(d.address + 5);
        memcpy(bytes + 1, &rel, 4);
        if (!Write(d.address, bytes, d.size)) {
            Log("writing failed - plugin off", true, true);
            Remove();
            return false;
        }
        g_applied.push_back(a);
    }
    return true;
}

// checkModule=false only in the test harness (exe image mapped by hand at 0x400000)
bool Install(bool checkModule = true) {
    if (checkModule) LoadConfig();
    char line[3600];
    if (checkModule && reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != kImageBase) {
        Log("LA_IndoorCulling " LAIC_VERSION " loaded. Exe is not at 0x400000, so it is not Gothic2.exe. No patch.", true);
        return false;
    }
    int bad = 0;
    std::string badList;
    for (int i = 0; i < kNumRanges; ++i) {
        const uint32_t h = RangeHash(kRanges[i]);
        if (h != kExpected[i]) {
            ++bad;
            char b[200];
            Fmt(b, "; DIFFERS 0x%08lX..0x%08lX (%s) hash 0x%08lX", static_cast<unsigned long>(kRanges[i].begin),
                      static_cast<unsigned long>(kRanges[i].end), kRanges[i].what, static_cast<unsigned long>(h));
            badList += b;
        }
    }
    Fmt(line, "LA_IndoorCulling " LAIC_VERSION " loaded. Gothic2.exe %lu bytes, code check %s (%d ranges)%s",
              static_cast<unsigned long>(checkModule ? ExeFileSize() : 0), bad ? "DIFFERS" : "ok", kNumRanges, badList.c_str());
    Log(line, true, bad != 0);
    if (!g_enabled) {
        Log("LA_IndoorCulling: Enabled=0, no patch.", true);
        return false;
    }
    if (checkModule && ExeFileSize() != kExeSize) {
        Log("LA_IndoorCulling: Gothic2.exe size is not 9038140 bytes (Steam 2.6 fix) - no patch.", true, true);
        return false;
    }
    if (bad) {
        Log("LA_IndoorCulling: code differs from the Steam 2.6 fix exe - no patch.", true, true);
        return false;
    }
    if (!ApplyAll()) return false;
    g_active = true;
    g_installed = true;
    InvalidateChannel();
    SetChannelState(true);
    if (g_modeInvalid) Log("LA_IndoorCulling: unknown Mode value in the ini - using Mode=alpha (allowed: alpha, all, list)", true, true);
    std::string pats;
    for (const auto& p : g_patterns) pats += (pats.empty() ? "" : ",") + p;
    Fmt(line, "LA_IndoorCulling " LAIC_VERSION ": active, Mode=%s, Source=%d, NeighbourSectors=%d, DryRun=%d%s%s", kModeNames[g_mode], g_source,
        g_neighbours, g_dryRun, g_mode == 2 ? ", Visuals=" : "", g_mode == 2 ? pats.c_str() : "");
    Log(line, true);
    return true;
}

void LogSummary() {
    if (!g_installed) return;
    int listedManaged = 0, managed = 0, undecided = 0;
    if (g_log || g_diag) {
        for (const Entry& w : g_vobs) {
            if (!w.managed) continue;
            ++managed;
            if (w.pending) ++undecided;
            if (MatchesList(BaseName(VisualName(w.visual)))) ++listedManaged;
        }
        char l2[300];
        Fmt(l2, "LA_IndoorCulling at exit: %d vobs managed (%d still undecided), %d of them with a Visuals name", managed, undecided, listedManaged);
        Log(l2, true);
    }
    char line[500];
    LARGE_INTEGER qf;
    QueryPerformanceFrequency(&qf);
    const double us = qf.QuadPart ? 1.0e6 / double(qf.QuadPart) : 0.0;
    Fmt(line, "LA_IndoorCulling summary: Mode=%s, %lld frames (%lld engine sector pass, %lld camera sector), per-frame update %.1f us average, "
              "%.1f us max; %lld flag writes, %lld scans, %lld save restores, %lld foreign changes, %lld moved, undecided later alpha %lld / opaque %lld, %d vobs held; log lines dropped %d",
              kModeNames[g_mode], g_frames, g_framesEngine, g_framesCamera, g_frames ? double(g_frameTicks) * us / double(g_frames) : 0.0,
              double(g_frameTicksMax) * us, g_flagWrites, g_scans, g_saveRestores, g_foreignChanges, g_moved, g_pendingYes, g_pendingNo, int(g_vobs.size()), g_logDropped);
    Log(line, true);
}

}  // namespace laic

// Change channel lookup (stable C ABI 1, include\la_ic_show_channel.h). Exported undecorated; returns NULL for an ABI
// this build does not provide. The block is static data of this pinned DLL: valid until the process ends.
extern "C" __declspec(dllexport) const LA_IC_ShowChannel* __cdecl LA_IndoorCulling_GetShowChannel(uint32_t abi) {
    return abi == LA_IC_ABI ? &laic::g_channel : nullptr;
}

#ifndef LAIC_NO_DLLMAIN
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        laic::g_module = module;
        DisableThreadLibraryCalls(module);
        HMODULE pinned = nullptr;  // never unloaded while the game runs: no hook can return into freed code
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&laic::Install), &pinned);
        laic::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        laic::LogSummary();
        if (reserved == nullptr) {  // unloaded while the game keeps running: show everything again, keep the references
            {
                laic::Guard guard;
                laic::RestoreAll();
                laic::Remove();
                laic::SetChannelState(false);
                laic::InvalidateChannel();
            }
        }
        laic::CloseLog();
    }
    return TRUE;
}
#endif
