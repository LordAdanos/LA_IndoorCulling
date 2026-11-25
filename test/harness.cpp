// LA_IndoorCulling test harness (own code, MIT like the plugin). Gothic is never started: the Steam Gothic2.exe is mapped
// read-only into this 32-bit process (loader ..\src\la_exe_image.h, no engine init needed) for the code check and the
// patch sites; the sector logic runs against a small hand-built world (sectors, polygons, materials, vobs, vob tree)
// in the same memory layout the engine uses (doc\ADDRESSES.md).
//
// Usage: laic_harness.exe <Gothic2.exe> <test>
//   fingerprint : per-range code hashes of the mapped exe vs. the values compiled into the plugin
//   patchcheck  : both sites original -> patched (call/jmp to our stubs) -> restored; foreign bytes -> refused
//   names       : visual name list (base name, extension, '*' prefix), decal name via material -> texture
//   logic       : fake world (Mode=list): collection, engine sector pass, camera sector (+ neighbours), foreign change,
//                 save, vob leaving the world, reference counts, DryRun
//   modes       : Mode=alpha / all / list on one world; never NPCs, items, mobs, lights, physics vobs, children of
//                 moving vobs, models; alpha by blend function, colour alpha, texture alpha, per submesh / polygon
//   edge        : ini parsing, Diag scan, alpha by blend / colour only, undecided textures, opaque decals, bad sector
//                 pointers, garbage counts, sector list replaced, grandparents / siblings of moving vobs, stale
//                 bspFrameCtr, NaN camera, TraceRay fault, moved vob, indoor world mode
//   stubs       : the naked render / save stubs called like the engine calls them (registers, stack, fs:[0])
#define LAIC_NO_DLLMAIN
#include "../src/la_indoorculling.cpp"
#include "../src/la_exe_image.h"

#include <limits>

namespace {

int g_checks = 0, g_failed = 0;
#define CHECK(c)                                          \
    do {                                                  \
        ++g_checks;                                       \
        if (!(c)) {                                       \
            ++g_failed;                                   \
            printf("  FAIL line %d: %s\n", __LINE__, #c); \
        }                                                 \
    } while (0)

using namespace laic;

// ---------------------------------------------------------------- fake engine objects (engine layout)
struct Mem {
    std::vector<uint8_t*> blocks;
    uint32_t Alloc(size_t n) {
        uint8_t* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        blocks.push_back(p);
        return uint32_t(reinterpret_cast<uintptr_t>(p));
    }
    ~Mem() {
        for (uint8_t* p : blocks) VirtualFree(p, 0, MEM_RELEASE);
    }
};
template <class T> void Put(uint32_t a, T v) { *reinterpret_cast<T*>(a) = v; }
template <class T> T Get(uint32_t a) { return *reinterpret_cast<T*>(a); }

uint32_t MakeString(Mem& m, uint32_t at, const char* text) {  // zSTRING at `at`
    const uint32_t data = m.Alloc(256);
    strcpy_s(reinterpret_cast<char*>(data), 256, text);
    Put<uint32_t>(at + kStrData, data);
    Put<int>(at + kStrLen, int(strlen(text)));
    return at;
}

struct FakeWorld {
    Mem m;
    uint32_t world = 0, tree = 0, sectorArr = 0;
    std::vector<uint32_t> sectors, vobs, groundPolys;
    uint32_t outdoorPoly = 0;
    uint32_t game = 0, cam = 0, camVob = 0;
    uint32_t lastNode = 0;

    uint32_t Sector(const char* name) {
        const uint32_t s = m.Alloc(0x60);
        MakeString(m, s + kSectorName, name);
        sectors.push_back(s);
        return s;
    }
    uint32_t Poly(uint32_t sectorFront, uint32_t sectorBack, uint8_t flags) {
        const uint32_t mat = m.Alloc(0x80);
        Put<uint32_t>(mat + kMatSectorFront, sectorFront);
        Put<uint32_t>(mat + kMatSectorBack, sectorBack);
        const uint32_t p = m.Alloc(0x40);
        Put<uint32_t>(p + kPolyMaterial, mat);
        Put<uint8_t>(p + kPolyFlags, flags);
        return p;
    }
    void Portal(uint32_t a, uint32_t b) {  // portal polygon of sector a with back sector b
        const uint32_t poly = Poly(a, b, kPolyFlagSector | 1);
        uint32_t arr = Get<uint32_t>(a + kSectorPortals);
        int n = Get<int>(a + kSectorNumPortals);
        if (!arr) {
            arr = m.Alloc(64 * 4);
            Put<uint32_t>(a + kSectorPortals, arr);
        }
        Put<uint32_t>(arr + 4u * uint32_t(n), poly);
        Put<int>(a + kSectorNumPortals, n + 1);
    }
    // material: blend function 1 (none), opaque colour, texture without alpha unless `alpha`
    uint32_t Material(bool alpha, const char* texName = "TEX.TGA") {
        const uint32_t mat = m.Alloc(0x100), tex = m.Alloc(0x100);
        Put<int8_t>(mat + kMatAlphaFunc, 1);
        Put<uint8_t>(mat + kMatColorAlpha, 255);
        Put<uint32_t>(mat + kMatTexture, tex);
        Put<uint8_t>(tex + kTexFlags, alpha ? kTexHasAlpha : 0);
        Put<uint8_t>(tex + kResCacheState, kResCachedIn);  // texture cached in: has-alpha bit known
        MakeString(m, tex + kObjName, texName);
        return mat;
    }
    enum Kind { kDecal, kProg, kMeshV, kModel };
    // vob with a visual of the given name, ground poly in `sector` (0 = outdoor). Decal: name on material -> texture;
    // prog mesh: two submeshes (opaque + `alpha`); zCMesh: three polygons (opaque, opaque, `alpha`); model: other vtable.
    uint32_t Vob(const char* visualName, uint32_t sector, Kind kind, bool alpha = true, bool show = true, uint32_t vobVtbl = kVtblVob,
                 uint32_t parentVob = 0, uint8_t extraFlags = 0) {
        uint32_t visual = m.Alloc(0x100);
        if (kind == kDecal) {
            Put<uint32_t>(visual, kVtblDecal);
            Put<uint32_t>(visual + kDecalMaterial, Material(alpha, visualName));
        } else if (kind == kProg) {
            Put<uint32_t>(visual, kVtblProgMesh);
            MakeString(m, visual + kObjName, visualName);
            const uint32_t subs = m.Alloc(2 * kSubMeshStride);
            Put<uint32_t>(subs + kSubMeshMaterial, Material(false));
            Put<uint32_t>(subs + kSubMeshStride + kSubMeshMaterial, Material(alpha));
            Put<uint32_t>(visual + kProgSubMeshes, subs);
            Put<int>(visual + kProgNumSubMeshes, 2);
        } else if (kind == kMeshV) {
            Put<uint32_t>(visual, kVtblMesh);
            MakeString(m, visual + kObjName, visualName);
            const uint32_t opaque = Material(false), last = Material(alpha), polys = m.Alloc(3 * 4);
            for (int i = 0; i < 3; ++i) {
                const uint32_t p = m.Alloc(0x40);
                Put<uint32_t>(p + kPolyMaterial, i < 2 ? opaque : last);
                Put<uint32_t>(polys + 4u * uint32_t(i), p);
            }
            Put<uint32_t>(visual + kMeshPolyList, polys);
            Put<int>(visual + kMeshNumPolys, 3);
        } else {
            Put<uint32_t>(visual, 0x0083234C);  // zCModel
            MakeString(m, visual + kObjName, visualName);
        }
        const uint32_t vob = m.Alloc(0x200);
        Put<uint32_t>(vob, vobVtbl);
        Put<int>(vob + kObjRefCtr, 1);
        Put<uint32_t>(vob + kVobVisual, visual);
        Put<uint32_t>(vob + kVobHomeWorld, world);
        Put<uint32_t>(vob + kVobGroundPoly, sector ? Poly(sector, sector, kPolyFlagSector) : outdoorPoly);
        Put<uint8_t>(vob + kVobFlags, uint8_t((show ? 1 : 0) | extraFlags));
        // tree node: appended as last child of the parent's node (or of the root)
        const uint32_t node = m.Alloc(0x20);
        Put<uint32_t>(node + kTreeData, vob);
        Put<uint32_t>(vob + kVobTreeNode, node);
        const uint32_t parentNode = parentVob ? Get<uint32_t>(parentVob + kVobTreeNode) : world + kWorldVobTree;
        uint32_t c = Get<uint32_t>(parentNode + kTreeFirstChild);
        if (!c) {
            Put<uint32_t>(parentNode + kTreeFirstChild, node);
        } else {
            while (Get<uint32_t>(c + kTreeNext)) c = Get<uint32_t>(c + kTreeNext);
            Put<uint32_t>(c + kTreeNext, node);
        }
        vobs.push_back(vob);
        return vob;
    }    void Build() {
        world = m.Alloc(0x400);
        tree = world + kWorldBsp;
        Put<int>(tree + kBspMode, 1);
        Put<uint32_t>(tree + kBspFrame, 100);
        outdoorPoly = Poly(0, 0, 0);
        game = m.Alloc(0x100);
        Put<uint32_t>(game + kGameWorld, world);
        cam = m.Alloc(0x1000);
        camVob = m.Alloc(0x200);
        Put<uint32_t>(cam + kCamVob, camVob);
    }
    void FinishSectors() {
        sectorArr = m.Alloc(4 * sectors.size() + 4);
        for (size_t i = 0; i < sectors.size(); ++i) Put<uint32_t>(sectorArr + 4u * uint32_t(i), sectors[i]);
        Put<uint32_t>(tree + kBspSectors, sectorArr);
        Put<int>(tree + kBspNumSectors, int(sectors.size()));
    }
};

FakeWorld* g_fw = nullptr;
uint32_t g_fakeCamSector = 0;  // the fake TraceRay hits a sector polygon of this sector (0 = outdoor ground)
int g_fakeTraceCalls = 0;

// stands in for zCBspTree::TraceRay (thiscall: ecx = tree, 6 stack args, callee pops them = __fastcall with edx unused)
int __fastcall FakeTraceRay(uint32_t /*tree*/, void* /*edx*/, const float* start, const float* end, int flags, float* inters,
                            uint32_t* poly, void* /*vobs*/) {
    ++g_fakeTraceCalls;
    (void)flags;
    inters[0] = start[0];
    inters[1] = end[1] > start[1] ? start[1] + 50.0f : start[1] - 50.0f;
    inters[2] = start[2];
    *poly = g_fakeCamSector ? g_fw->Poly(g_fakeCamSector, g_fakeCamSector, kPolyFlagSector) : g_fw->outdoorPoly;
    return 1;
}

// one engine frame: OnBefore, (engine sector pass: counter +1 and the listed sectors activated), OnAfter
void Frame(FakeWorld& w, bool engineRan, std::initializer_list<uint32_t> activated) {
    OnBeforeBspRender(w.tree);
    if (engineRan) {
        const uint32_t ctr = Get<uint32_t>(w.tree + kBspFrame);
        Put<uint32_t>(kBspFrameCtr, ctr);
        for (uint32_t s : activated) Put<uint32_t>(s + kSectorActivated, ctr);
        Put<uint32_t>(w.tree + kBspFrame, ctr + 1);
    }
    OnAfterBspRender(w.tree);
}
int Shown(uint32_t vob) { return Get<uint8_t>(vob + kVobFlags) & 1; }

// ---------------------------------------------------------------- tests
int TestFingerprint() {
    int bad = 0;
    printf("constexpr uint32_t kExpected[kNumRanges] = {\n");
    for (int i = 0; i < kNumRanges; ++i) {
        const uint32_t h = RangeHash(kRanges[i]);
        printf("    0x%08Xu,  // 0x%08X..0x%08X %s%s\n", h, kRanges[i].begin, kRanges[i].end, kRanges[i].what, h == kExpected[i] ? "" : "  <- DIFFERS from plugin");
        if (h != kExpected[i]) ++bad;
    }
    printf("};\n");
    // spot checks of the facts the plugin relies on, straight from the bytes
    CHECK(Get<float>(kRayDepth) == 50000.0f);
    CHECK(Get<uint8_t>(0x005306D2) == 0x6A && Get<uint8_t>(0x005306D3) == kCamRayFlags);  // push 0x60
    CHECK(Get<uint32_t>(0x0052E503) == kVobGroundPoly);                                      // mov eax,[ecx+0xBC]
    CHECK(Get<uint8_t>(0x0052E50D) == kPolyMaterial && Get<uint8_t>(0x0052E510) == kMatSectorFront);
    CHECK(Get<uint32_t>(0x0052E52B) == kVobFlags && Get<uint8_t>(0x0052E52F) == kVobShowVisual);
    CHECK(Get<uint8_t>(0x00534724) == kSectorActivated && Get<uint32_t>(0x00534701) == kBspFrameCtr);
    CHECK(Get<uint32_t>(0x00530AB4) == kBspFrame);
    CHECK(Get<uint16_t>(0x005327C2) == 0x18);  // ret 0x18
    CHECK(Get<uint32_t>(0x00621826) == kWorldBsp);
    // new facts of the class / alpha filter
    CHECK(Get<uint32_t>(0x005FE26D) == kVtblVob && Get<uint32_t>(0x005C6B5C) == kVtblProgMesh);  // mov [esi],imm32 (C7 06)
    CHECK(Get<uint32_t>(0x00566E72) == kVtblMesh && Get<uint32_t>(0x006052B0) == kVtblLevelCompo);
    CHECK(Get<uint8_t>(0x005F3414) == 0x34 && Get<uint8_t>(0x005F3417) == kTexHasAlpha);        // mov al,[ecx+0x34]; and eax,1
    CHECK(Get<uint8_t>(0x00534ECE) == kMatAlphaFunc && Get<uint8_t>(0x00534EDC) == kMatColorAlpha);
    CHECK(Get<uint32_t>(0x005C9CD9) == kProgNumSubMeshes && Get<uint32_t>(0x005C9D18) == kProgSubMeshes && Get<uint8_t>(0x005C9D20) == kSubMeshStride);
    CHECK(Get<uint8_t>(0x0056543F) == kMatTexture);
    CHECK(Get<uint8_t>(0x00530AC7) == 0xC3);  // zCBspTree::Render ends in a plain ret
    CHECK(Get<uint8_t>(0x005C4A55) == 0x4C && Get<uint8_t>(0x005C4A59) == kResCachedIn);  // [esi+0x4c] & 3 == 3
    CHECK(Get<uint8_t>(0x005672F1) == kMeshNumPolys && Get<uint8_t>(0x005672FA) == kMeshPolyList);
    CHECK(Get<uint32_t>(0x005F737F) == kTexFlags && Get<uint8_t>(0x005F738C) == kTexHasAlpha);
    CHECK(Get<uint8_t>(0x0061D197) == kVobStatic && Get<uint8_t>(0x0061D1A5) == kVobPhysics && Get<uint8_t>(0x006CFFC1) == kVobStatic);
    printf("RESULT fingerprint: %d of %d ranges differ, %d of %d checks failed\n", bad, kNumRanges, g_failed, g_checks);
    return bad || g_failed ? 1 : 0;
}

int TestPatch() {
    // the patch definitions hold the exe's bytes
    for (const PatchDef& d : kPatches) CHECK(memcmp(reinterpret_cast<const void*>(d.address), d.original, d.size) == 0);
    // call site really calls zCBspTree::Render
    CHECK(Get<uint8_t>(kRenderCall) == 0xE8 && kRenderCall + 5 + Get<int32_t>(kRenderCall + 1) == kBspRender);
    CHECK(ApplyAll());
    CHECK(Get<uint8_t>(kRenderCall) == 0xE8 &&
          kRenderCall + 5 + uint32_t(Get<int32_t>(kRenderCall + 1)) == uint32_t(reinterpret_cast<uintptr_t>(&StubRender)));
    CHECK(Get<uint8_t>(kWriteSave) == 0xE9 &&
          kWriteSave + 5 + uint32_t(Get<int32_t>(kWriteSave + 1)) == uint32_t(reinterpret_cast<uintptr_t>(&StubSave)));
    CHECK(Get<uint8_t>(kWriteSave + 5) == 0x90 && Get<uint8_t>(kWriteSaveBack) == 0x6A);  // next instruction push -1 intact
    Remove();
    for (const PatchDef& d : kPatches) CHECK(memcmp(reinterpret_cast<const void*>(d.address), d.original, d.size) == 0);
    // foreign patch at the save entry -> nothing written at all
    const uint8_t foreign[6] = {0xE9, 0x11, 0x22, 0x33, 0x44, 0x90};
    uint8_t saved[6];
    memcpy(saved, reinterpret_cast<void*>(kWriteSave), 6);
    Write(kWriteSave, foreign, 6);
    CHECK(!ApplyAll());
    CHECK(Get<uint8_t>(kRenderCall) == 0xE8 && kRenderCall + 5 + Get<int32_t>(kRenderCall + 1) == kBspRender);
    Write(kWriteSave, saved, 6);
    printf("RESULT patchcheck: %d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}

int TestNames() {
    CHECK(BaseName("NW_CAVEWEBS_V201.3DS") == "NW_CAVEWEBS_V201");
    CHECK(BaseName("owdispiderwebhang.tga") == "OWDISPIDERWEBHANG");
    CHECK(BaseName("Meshes\\x\\Nw_Misc_SpiderWebs_01.MRM") == "NW_MISC_SPIDERWEBS_01");
    SetPatterns(kDefaultVisuals);
    CHECK(g_patterns.size() == 4);
    CHECK(MatchesList("NW_CAVEWEBS_V201"));
    CHECK(MatchesList("NW_MISC_SPIDERWEBS_01"));
    CHECK(MatchesList("DECAL_MISC_SPIDERWEBHANG"));
    CHECK(MatchesList("OWDISPIDERWEB"));
    CHECK(MatchesList("OWDISPIDERWEBHANG"));
    CHECK(!MatchesList("NW_CAVEWEBS_V2011"));
    CHECK(!MatchesList("MODISPIDERSILK01"));
    CHECK(!MatchesList(""));
    SetPatterns(" nw_a.3ds ;  B* ,,");
    CHECK(g_patterns.size() == 2 && g_patterns[0] == "NW_A" && g_patterns[1] == "B*");
    CHECK(MatchesList("BXYZ") && MatchesList("B") && !MatchesList("NW_A1"));
    SetPatterns("A.B*,x\\y\\Pre*");
    CHECK(g_patterns.size() == 2 && g_patterns[0] == "A.B*" && g_patterns[1] == "PRE*");  // a '.' inside a prefix is kept
    {
        char tiny[8];
        CHECK(Fmt(tiny, "%s", "0123456789") == 7 && strlen(tiny) == 7);  // truncates, never aborts
    }
    SetPatterns(kDefaultVisuals);
    FakeWorld w;
    g_fw = &w;
    w.Build();
    const uint32_t d = w.Vob("DECAL_MISC_SPIDERWEBHANG.TGA", 0, FakeWorld::kDecal);
    const uint32_t p = w.Vob("NW_CAVEWEBS_V201.3DS", 0, FakeWorld::kProg);
    CHECK(VisualName(Get<uint32_t>(d + kVobVisual)) == "DECAL_MISC_SPIDERWEBHANG.TGA");
    CHECK(VisualName(Get<uint32_t>(p + kVobVisual)) == "NW_CAVEWEBS_V201.3DS");
    CHECK(VisualName(0) == "");
    printf("RESULT names: %d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}

int TestLogic() {
    FakeWorld w;
    g_fw = &w;
    w.Build();
    const uint32_t sewer = w.Sector("KANAL_01"), sewer2 = w.Sector("KANAL_02"), house = w.Sector("HAUS_01");
    w.Portal(sewer, sewer2);
    w.FinishSectors();
    const uint32_t web1 = w.Vob("NW_CAVEWEBS_V201.3DS", sewer, FakeWorld::kProg);
    const uint32_t web2 = w.Vob("DECAL_MISC_SPIDERWEBHANG.TGA", sewer, FakeWorld::kDecal);
    const uint32_t web3 = w.Vob("OWDISPIDERWEBHANG.TGA", sewer2, FakeWorld::kDecal);
    const uint32_t web4 = w.Vob("NW_MISC_SPIDERWEBS_01.3DS", house, FakeWorld::kProg);
    const uint32_t outdoorWeb = w.Vob("NW_CAVEWEBS_V201.3DS", 0, FakeWorld::kProg);
    const uint32_t other = w.Vob("NW_CITY_BARREL.3DS", sewer, FakeWorld::kProg);
    const uint32_t hiddenWeb = w.Vob("NW_CAVEWEBS_V201.3DS", sewer, FakeWorld::kProg, true, false);
    Put<uint32_t>(kOGame, w.game);
    Put<uint32_t>(kActiveCam, w.cam);
    g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FakeTraceRay));
    g_active = true;
    g_source = 0;
    g_neighbours = 1;
    g_dryRun = 0;
    g_mode = 2;  // list
    SetPatterns(kDefaultVisuals);

    // engine pass ran, nothing activated: all four indoor webs hidden; outdoor web, other visual, hidden web untouched
    Frame(w, true, {});
    CHECK(g_vobs.size() == 4);
    CHECK(!Shown(web1) && !Shown(web2) && !Shown(web3) && !Shown(web4));
    CHECK(Shown(outdoorWeb) && Shown(other) && !Shown(hiddenWeb));
    CHECK(Get<int>(web1 + kObjRefCtr) == 2 && Get<int>(outdoorWeb + kObjRefCtr) == 1 && Get<int>(hiddenWeb + kObjRefCtr) == 1);
    // sewer activated through a portal
    Frame(w, true, {sewer});
    CHECK(Shown(web1) && Shown(web2) && !Shown(web3) && !Shown(web4));
    // next frame: not activated again -> hidden (the old counter value no longer matches)
    Frame(w, true, {});
    CHECK(!Shown(web1) && !Shown(web2));
    // renderer replacement: engine pass skipped -> camera sector
    g_fakeCamSector = 0;
    Frame(w, false, {});
    CHECK(!Shown(web1) && !Shown(web3) && !Shown(web4));
    g_fakeCamSector = sewer;
    Frame(w, false, {});
    CHECK(Shown(web1) && Shown(web2) && Shown(web3) && !Shown(web4));  // sewer2 is one portal away
    g_neighbours = 0;
    Frame(w, false, {});
    CHECK(Shown(web1) && !Shown(web3));
    g_neighbours = 1;
    // camera missing: unknown, nothing hidden (the renderer replacement then behaves as without the plugin)
    Put<uint32_t>(kActiveCam, 0);
    Frame(w, false, {});
    CHECK(Shown(web1) && Shown(web2) && Shown(web3) && Shown(web4));
    Put<uint32_t>(kActiveCam, w.cam);
    // Source=1: camera sector even when the engine pass ran
    g_source = 1;
    g_fakeCamSector = house;
    Frame(w, true, {sewer});
    CHECK(!Shown(web1) && Shown(web4));
    g_source = 0;
    // foreign change: a script shows web1 while we hid it -> left alone
    Frame(w, true, {});
    CHECK(!Shown(web1));
    Put<uint8_t>(web1 + kVobFlags, uint8_t(Get<uint8_t>(web1 + kVobFlags) | 1));
    Frame(w, true, {});
    CHECK(Shown(web1) && g_foreignChanges == 1);
    Frame(w, true, {});
    CHECK(Shown(web1));
    // save: every hidden managed vob is shown before the archive is written
    CHECK(!Shown(web2) && !Shown(web4));
    OnBeforeSave();
    CHECK(Shown(web2) && Shown(web3) && Shown(web4));
    Frame(w, true, {});
    CHECK(!Shown(web2) && !Shown(web4));
    // a vob leaves the world (load / level change): everything shown again, references dropped, collected again
    const long long scans = g_scans;
    Put<uint32_t>(web3 + kVobTreeNode, 0);
    Put<uint32_t>(web3 + kVobHomeWorld, 0);
    Frame(w, true, {});
    CHECK(g_scans == scans + 1);
    CHECK(Get<int>(web3 + kObjRefCtr) == 1);         // released (2 -> 1)
    CHECK(Shown(web3));                              // restored before release
    CHECK(g_vobs.size() == 3);                       // web1 (now foreign-shown, still listed) web2 web4
    CHECK(Get<int>(web2 + kObjRefCtr) == 2);
    // other world (inventory view): nothing happens
    FakeWorld inv;
    inv.Build();
    const long long frames = g_frames;
    Frame(inv, true, {});
    CHECK(g_frames == frames);
    // DryRun: nothing written
    g_dryRun = 1;
    const uint8_t before = Get<uint8_t>(web2 + kVobFlags);
    Frame(w, true, {sewer});
    CHECK(Get<uint8_t>(web2 + kVobFlags) == before);
    g_dryRun = 0;
    // indoor world mode: everything shown again, nothing held, nothing written afterwards
    Put<int>(w.tree + kBspMode, 0);
    Frame(w, true, {});
    CHECK(g_vobs.empty() && Shown(web2) && Shown(web4));
    const long long writes = g_flagWrites;
    Frame(w, true, {});
    CHECK(g_flagWrites == writes);
    Put<int>(w.tree + kBspMode, 1);
    Frame(w, true, {});
    CHECK(!Shown(web2));
    // world changed (sector list replaced): restore + collect again
    ReleaseAll(true);
    CHECK(Get<int>(web2 + kObjRefCtr) == 1 && Shown(web2) && Shown(web4));
    printf("RESULT logic: %d of %d checks failed (traceray calls %d)\n", g_failed, g_checks, g_fakeTraceCalls);
    return g_failed ? 1 : 0;
}

int TestModes() {
    Put<uint32_t>(kActiveCam, 0);
    g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FakeTraceRay));
    g_active = true;
    g_source = 0;
    g_neighbours = 1;
    g_dryRun = 0;
    SetPatterns(kDefaultVisuals);
    {  // material rules
        FakeWorld w;
        g_fw = &w;
        w.Build();
        const uint32_t plain = w.Material(false), tex = w.Material(true), func = w.Material(false), col = w.Material(false), def = w.Material(false);
        Put<int8_t>(func + kMatAlphaFunc, 3);
        Put<uint8_t>(col + kMatColorAlpha, 128);
        Put<int8_t>(def + kMatAlphaFunc, 0);
        CHECK(MaterialAlpha(plain) == kAlphaNone && MaterialAlpha(def) == kAlphaNone && MaterialAlpha(0) == kAlphaNone);
        CHECK(MaterialAlpha(tex) == kAlphaTexture && MaterialAlpha(func) == kAlphaFunc && MaterialAlpha(col) == kAlphaColor);
        Put<int8_t>(func + kMatAlphaFunc, 7);  // out of range: not a blend function
        CHECK(MaterialAlpha(func) == kAlphaNone);
    }
    const int expected[3] = {5, 7, 1};  // alpha: a c d onTable onCompo; all: + b e; list: a
    for (int mode = 0; mode < 3; ++mode) {
        FakeWorld w;
        g_fw = &w;
        w.Build();
        const uint32_t s = w.Sector("HAUS_01");
        w.FinishSectors();
        Put<uint32_t>(kOGame, w.game);
        using K = FakeWorld;
        const uint32_t a = w.Vob("NW_CAVEWEBS_V201.3DS", s, K::kProg, true);
        const uint32_t b = w.Vob("NW_CITY_TABLE.3DS", s, K::kProg, false);
        const uint32_t c = w.Vob("DECAL_X.TGA", s, K::kDecal, true);
        const uint32_t d = w.Vob("MESH_A.3DS", s, K::kMeshV, true);
        const uint32_t e = w.Vob("MESH_B.3DS", s, K::kMeshV, false);
        const uint32_t npc = w.Vob("NPC.3DS", s, K::kProg, true, true, 0x0083D724);
        const uint32_t item = w.Vob("ITEM.3DS", s, K::kProg, true, true, 0x0083C804);
        const uint32_t mob = w.Vob("MOB.3DS", s, K::kProg, true, true, 0x0083D4D4);
        const uint32_t onMob = w.Vob("ONMOB.3DS", s, K::kProg, true, true, kVtblVob, mob);
        const uint32_t light = w.Vob("LIGHT.3DS", s, K::kProg, true, true, 0x00839A74);
        const uint32_t phys = w.Vob("PHYS.3DS", s, K::kProg, true, true, kVtblVob, 0, kVobPhysics);
        const uint32_t model = w.Vob("MODEL.MDS", s, K::kModel, true);
        const uint32_t onTable = w.Vob("ONTABLE.3DS", s, K::kProg, true, true, kVtblVob, b);
        const uint32_t compo = w.Vob("LEVEL.3DS", 0, K::kModel, true, true, kVtblLevelCompo);
        const uint32_t onCompo = w.Vob("ONCOMPO.3DS", s, K::kProg, true, true, kVtblVob, compo);
        const uint32_t outdoor = w.Vob("OUT.3DS", 0, K::kProg, true);
        const uint32_t physChildOk = w.Vob("ONPHYS.3DS", s, K::kProg, true, true, kVtblVob, phys);
        g_mode = mode;
        Frame(w, true, {});
        CHECK(int(g_vobs.size()) == expected[mode]);
        // never touched in any mode
        for (uint32_t v : {npc, item, mob, onMob, light, phys, model, compo, outdoor, physChildOk}) CHECK(Shown(v));
        for (uint32_t v : {npc, item, mob, onMob, light, phys, model, outdoor, physChildOk}) CHECK(Get<int>(v + kObjRefCtr) == 1);
        if (mode == 0) {
            CHECK(!Shown(a) && Shown(b) && !Shown(c) && !Shown(d) && Shown(e) && !Shown(onTable) && !Shown(onCompo));
        } else if (mode == 1) {
            CHECK(!Shown(a) && !Shown(b) && !Shown(c) && !Shown(d) && !Shown(e) && !Shown(onTable) && !Shown(onCompo));
        } else {
            CHECK(!Shown(a) && Shown(b) && Shown(c) && Shown(onTable));
        }
        Frame(w, true, {s});  // the room becomes visible: everything shown
        for (uint32_t v : {a, b, c, d, e, onTable, onCompo}) CHECK(Shown(v));
        ReleaseAll(true);
        g_world = 0;
    }
    printf("RESULT modes: %d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
// fake TraceRay that faults (stands for an engine fault inside the call)
int __fastcall FaultTraceRay(uint32_t, void*, const float*, const float*, int, float*, uint32_t*, void*) {
    return *reinterpret_cast<volatile int*>(uintptr_t(8));
}

int TestEdge() {
    g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FakeTraceRay));
    g_active = true;
    g_source = 0;
    g_neighbours = 1;
    g_dryRun = 0;
    SetPatterns(kDefaultVisuals);
    // --- ini: Mode parsing (case insensitive, unknown -> alpha + flagged), a Visuals list longer than the buffer
    {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring ini = exe;
        ini = ini.substr(0, ini.find_last_of(L'\\') + 1) + L"LA_IndoorCulling.ini";
        std::wstring longList = L"NW_A";
        for (int i = 0; i < 600; ++i) longList += L",X" + std::to_wstring(i);
        WritePrivateProfileStringW(L"LA_INDOORCULLING", L"Mode", L"ALL", ini.c_str());
        WritePrivateProfileStringW(L"LA_INDOORCULLING", L"Visuals", longList.c_str(), ini.c_str());
        LoadConfig();
        CHECK(g_mode == 1 && !g_modeInvalid && !g_patterns.empty() && g_patterns[0] == "NW_A");
        WritePrivateProfileStringW(L"LA_INDOORCULLING", L"Mode", L"List", ini.c_str());
        LoadConfig();
        CHECK(g_mode == 2 && !g_modeInvalid);
        WritePrivateProfileStringW(L"LA_INDOORCULLING", L"Mode", L"bogus", ini.c_str());
        LoadConfig();
        CHECK(g_mode == 0 && g_modeInvalid);
        DeleteFileW(ini.c_str());
        LoadConfig();  // no ini: defaults
        CHECK(g_mode == 0 && g_patterns.size() == 4);
        g_dryRun = 0;
        g_diag = 0;
    }
    using K = FakeWorld;
    // --- one world with every edge case
    FakeWorld w;
    g_fw = &w;
    w.Build();
    const uint32_t s1 = w.Sector("ROOM_A"), s2 = w.Sector("ROOM_B");
    const uint32_t foreignSector = w.m.Alloc(0x60);  // a "sector" that is not in this world's list
    w.FinishSectors();
    Put<uint32_t>(kOGame, w.game);
    Put<uint32_t>(kActiveCam, w.cam);
    // alpha only by blend function / only by colour alpha (textures opaque)
    const uint32_t byFunc = w.Vob("FUNC.3DS", s1, K::kProg, false);
    Put<int8_t>(Get<uint32_t>(Get<uint32_t>(Get<uint32_t>(byFunc + kVobVisual) + kProgSubMeshes) + kSubMeshStride) + kMatAlphaFunc, 2);
    const uint32_t byColor = w.Vob("COLOR.3DS", s1, K::kProg, false);
    Put<uint8_t>(Get<uint32_t>(Get<uint32_t>(Get<uint32_t>(byColor + kVobVisual) + kProgSubMeshes)) + kMatColorAlpha, 100);
    // undecided: texture not cached in (bit 0 meaningless) - later alpha / later opaque
    const uint32_t laterAlpha = w.Vob("LATER_A.3DS", s1, K::kProg, false);
    const uint32_t laterOpaque = w.Vob("LATER_O.3DS", s1, K::kProg, false);
    auto tex2 = [&](uint32_t v) { return Get<uint32_t>(Get<uint32_t>(Get<uint32_t>(Get<uint32_t>(v + kVobVisual) + kProgSubMeshes) + kSubMeshStride) + kMatTexture); };
    Put<uint8_t>(tex2(laterAlpha) + kResCacheState, 0);
    Put<uint8_t>(tex2(laterOpaque) + kResCacheState, 0);
    // opaque decal: always included in Mode=alpha
    const uint32_t opaqueDecal = w.Vob("DECAL_O.TGA", s1, K::kDecal, false);
    // mesh with alternating materials (opaque, alpha, opaque)
    const uint32_t alt = w.Vob("ALT.3DS", s1, K::kMeshV, false);
    {
        const uint32_t polys = Get<uint32_t>(Get<uint32_t>(alt + kVobVisual) + kMeshPolyList);
        Put<uint32_t>(Get<uint32_t>(polys + 4) + kPolyMaterial, w.Material(true));
    }
    // ground polygon in a sector that is not in the world's sector list
    const uint32_t badSec = w.Vob("BADSEC.3DS", s1, K::kProg, true);
    Put<uint32_t>(Get<uint32_t>(Get<uint32_t>(badSec + kVobGroundPoly) + kPolyMaterial) + kMatSectorFront, foreignSector);
    // garbage counts / pointers
    const uint32_t hugeSubs = w.Vob("HUGE.3DS", s1, K::kProg, true);
    Put<int>(Get<uint32_t>(hugeSubs + kVobVisual) + kProgNumSubMeshes, 0x7FFFFFFF);
    const uint32_t badSubs = w.Vob("BADSUBS.3DS", s1, K::kProg, true);
    Put<uint32_t>(Get<uint32_t>(badSubs + kVobVisual) + kProgSubMeshes, 0x00000123);  // below 64 KB: never read
    const uint32_t badPolys = w.Vob("BADPOLYS.3DS", s1, K::kMeshV, true);
    Put<uint32_t>(Get<uint32_t>(badPolys + kVobVisual) + kMeshPolyList, 0x7FFE0000);  // unmapped
    // moving grandparent: mob -> plain -> plain; second child of the mob
    const uint32_t mob = w.Vob("MOB.3DS", 0, K::kProg, true, true, 0x0083D4D4);
    const uint32_t child = w.Vob("CHILD.3DS", s1, K::kProg, true, true, kVtblVob, mob);
    const uint32_t grandChild = w.Vob("GRAND.3DS", s1, K::kProg, true, true, kVtblVob, child);
    const uint32_t child2 = w.Vob("CHILD2.3DS", s1, K::kProg, true, true, kVtblVob, mob);
    const uint32_t afterMob = w.Vob("AFTERMOB.3DS", s2, K::kProg, true);  // sibling of the mob: fine
    g_mode = 0;
    g_diag = 1;  // the whole Diag path (MeasureAbove, per-vob lines)
    g_diagMaxLines = 1000;
    Frame(w, true, {});
    g_diag = 0;
    // collected: byFunc byColor laterAlpha laterOpaque(pending) opaqueDecal alt afterMob = 7
    CHECK(g_vobs.size() == 7);
    CHECK(!Shown(byFunc) && !Shown(byColor) && !Shown(opaqueDecal) && !Shown(alt) && !Shown(afterMob));
    CHECK(!Shown(laterAlpha) && !Shown(laterOpaque));  // undecided: handled like alpha until decided
    for (uint32_t v : {badSec, hugeSubs, badSubs, badPolys, mob, child, grandChild, child2}) CHECK(Shown(v) && Get<int>(v + kObjRefCtr) == 1);
    // the textures get cached in: one has alpha, the other not
    Put<uint8_t>(tex2(laterAlpha) + kResCacheState, kResCachedIn);
    Put<uint8_t>(tex2(laterAlpha) + kTexFlags, kTexHasAlpha);
    Put<uint8_t>(tex2(laterOpaque) + kResCacheState, kResCachedIn);
    Frame(w, true, {});
    CHECK(!Shown(laterAlpha) && Shown(laterOpaque) && g_pendingYes == 1 && g_pendingNo == 1);
    Frame(w, true, {s1});
    CHECK(Shown(laterAlpha) && Shown(byFunc));
    Frame(w, true, {});
    CHECK(!Shown(laterAlpha) && Shown(laterOpaque));
    // stale bspFrameCtr (a replacement advanced the counter but did not run the pass): camera rule, not "all hidden"
    {
        const long long cam = g_framesCamera;
        g_fakeCamSector = s1;
        OnBeforeBspRender(w.tree);
        Put<uint32_t>(w.tree + kBspFrame, Get<uint32_t>(w.tree + kBspFrame) + 1);  // kBspFrameCtr left stale
        OnAfterBspRender(w.tree);
        CHECK(g_framesCamera == cam + 1 && Shown(byFunc) && Shown(laterAlpha) && !Shown(afterMob));
        g_fakeCamSector = 0;
    }
    // NaN camera position: unknown -> nothing hidden
    {
        Put<float>(w.camVob + kVobTrafo + 7 * 4, std::numeric_limits<float>::quiet_NaN());
        Frame(w, false, {});
        CHECK(Shown(byFunc) && Shown(afterMob));
        Put<float>(w.camVob + kVobTrafo + 7 * 4, 0.0f);
        Frame(w, false, {});
        CHECK(!Shown(byFunc) && !Shown(afterMob));  // outdoors again
    }
    // TraceRay faults: unknown -> nothing hidden, no crash
    {
        g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FaultTraceRay));
        Frame(w, false, {});
        CHECK(Shown(byFunc) && Shown(afterMob));
        g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FakeTraceRay));
        Frame(w, true, {});
        CHECK(!Shown(byFunc));
    }
    // a collected vob moves (script): shown again, left alone
    {
        const long long moved = g_moved;
        Put<float>(byFunc + kVobTrafo + 3 * 4, 500.0f);
        Frame(w, true, {});
        CHECK(Shown(byFunc) && g_moved == moved + 1);
        Frame(w, true, {});
        CHECK(Shown(byFunc) && !Shown(byColor));
    }
    // sector list replaced (world reloaded with another sector array): rescan, indices remapped
    {
        const long long scans = g_scans;
        const uint32_t arr = w.m.Alloc(8);
        Put<uint32_t>(arr, s2);
        Put<uint32_t>(arr + 4, s1);  // other order
        Put<uint32_t>(w.tree + kBspSectors, arr);
        Frame(w, true, {s2});
        CHECK(g_scans == scans + 1);
        CHECK(Shown(afterMob) && !Shown(byColor));
        for (const Entry& e : g_vobs) CHECK(e.sectorIndex == (e.sector == s2 ? 0 : 1));
    }
    // the world switches to indoor mode: everything shown, nothing held
    {
        CHECK(!Shown(byColor));
        Put<int>(w.tree + kBspMode, 0);
        Frame(w, true, {});
        CHECK(Shown(byColor) && g_vobs.empty() && Get<int>(byColor + kObjRefCtr) == 1);
        Put<int>(w.tree + kBspMode, 1);
        Frame(w, true, {});
        CHECK(!Shown(byColor) && !g_vobs.empty());
    }
    ReleaseAll(true);
    g_world = 0;
    printf("RESULT edge: %d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
// fakes for the stubs
uint32_t g_seenTree = 0;
int __fastcall FakeBspRender(uint32_t tree, void*) {
    g_seenTree = tree;
    Put<uint32_t>(kBspFrameCtr, Get<uint32_t>(tree + kBspFrame));  // what the engine's Render does first
    Put<uint32_t>(tree + kBspFrame, Get<uint32_t>(tree + kBspFrame) + 1);
    return 0x12345;  // trash eax like the engine may
}
uint32_t g_tailEax = 0, g_tailFs = 0;
uint32_t g_tree = 0, g_outEbx = 0, g_outEsi = 0, g_outEdi = 0, g_outEbp = 0, g_espBefore = 0, g_espAfter = 0;
__declspec(naked) void SaveTail() {
    __asm {
        mov g_tailEax, eax
        mov eax, dword ptr fs:[0]
        mov g_tailFs, eax
        ret
    }
}

int TestStubs() {
    FakeWorld w;
    g_fw = &w;
    w.Build();
    const uint32_t sewer = w.Sector("KANAL_01");
    w.FinishSectors();
    const uint32_t web = w.Vob("NW_CAVEWEBS_V201.3DS", sewer, FakeWorld::kProg);
    Put<uint32_t>(kOGame, w.game);
    Put<uint32_t>(kActiveCam, w.cam);
    g_traceRay = reinterpret_cast<FnTraceRay>(reinterpret_cast<void*>(&FakeTraceRay));
    g_active = true;
    g_dryRun = 0;
    g_source = 0;
    g_mode = 2;
    SetPatterns(kDefaultVisuals);
    g_origBspRender = uint32_t(reinterpret_cast<uintptr_t>(&FakeBspRender));
    g_tree = w.tree;
    __asm {
        push ebx
        push esi
        push edi
        push ebp
        mov ebx, 0x11111111
        mov esi, 0x22222222
        mov edi, 0x33333333
        mov ebp, 0x44444444
        mov g_espBefore, esp
        mov ecx, g_tree
        call StubRender
        mov g_espAfter, esp
        mov g_outEbx, ebx
        mov g_outEsi, esi
        mov g_outEdi, edi
        mov g_outEbp, ebp
        pop ebp
        pop edi
        pop esi
        pop ebx
    }
    CHECK(g_seenTree == g_tree);
    CHECK(g_outEbx == 0x11111111 && g_outEsi == 0x22222222 && g_outEdi == 0x33333333 && g_outEbp == 0x44444444);
    CHECK(g_espBefore == g_espAfter);
    CHECK(g_vobs.size() == 1 && !Shown(web));  // the frame counter advanced, sector not activated -> hidden
    // save stub: OnBeforeSave runs, then the replaced instruction (eax = fs:[0]) and the jump back
    g_saveBack = uint32_t(reinterpret_cast<uintptr_t>(&SaveTail));
    uint32_t sEbx = 0, sEsp0 = 0, sEsp1 = 0;
    __asm {
        push ebx
        mov ebx, 0x55555555
        mov sEsp0, esp
        call StubSave
        mov sEsp1, esp
        mov sEbx, ebx
        pop ebx
    }
    CHECK(Shown(web));
    CHECK(g_tailEax == g_tailFs && g_tailFs != 0);
    CHECK(sEbx == 0x55555555 && sEsp0 == sEsp1);
    ReleaseAll(true);
    printf("RESULT stubs: %d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (int code; laimg::RelaunchReserved("LAIC_CHILD", code)) return code;
    if (argc < 3) {
        printf("usage: laic_harness <Gothic2.exe> fingerprint|patchcheck|names|logic|modes|edge|stubs\n");
        return 2;
    }
    if (!laimg::MapExe(argv[1])) return 2;
    printf("exe %s, %u bytes\n", argv[1], laimg::ExeFileSize());
    const std::string t = argv[2];
    if (t == "fingerprint") return TestFingerprint();
    if (t == "patchcheck") return TestPatch();
    if (t == "names") return TestNames();
    if (t == "logic") return TestLogic();
    if (t == "modes") return TestModes();
    if (t == "edge") return TestEdge();
    if (t == "stubs") return TestStubs();
    printf("unknown test %s\n", argv[2]);
    return 2;
}
