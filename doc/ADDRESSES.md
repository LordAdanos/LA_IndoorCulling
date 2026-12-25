# Addresses

Gothic 2 NotR 2.6 fix, Steam `Gothic2.exe`: 9,038,140 bytes, ImageBase `0x00400000`.
Source: static analysis (disassembly / decompiled pseudocode) of this exe; the byte-level facts are re-checked from the
exe by `test\harness.cpp fingerprint`, the layout is exercised by `harness logic` / `modes` / `edge` / `stubs`, and the runtime values
by the in-game log (`doc\INGAME_TEST.md`). Analysis: `ANALYSE.md`.

## Exe check

Twenty-nine FNV-1a hashes, one per range (`kRanges` / `kExpected` in `src/la_indoorculling.cpp`). Any difference: no patch, and
the log names the range. Function entries are left out on purpose (renderer replacements detour
`zCBspTree::Render` and `zCWorld::Render` there), and so is the call at `0x0053069D` (`zMAT4::GetTranslation` of the
camera vob), which camera plugins redirect.

| Range | Hash | What the plugin relies on |
|---|---|---|
| `0x0052E4E8`–`0x0052E536` | `0x2866BFFC` | `AddVobsToRenderListOutdoor` (outdoor leaf): a vob whose `+0xBC` ground polygon has a material with a sector (`+0x18` → `+0x44` ≠ 0) is skipped; then the show-visual test `test byte [ecx+0x104],1` |
| `0x00535180`–`0x00535199` | `0x723CB5E8` | `zCBspTree::GetSectorNameVobIsIn`: `vob+0xBC` → `poly+0x18` → `material+0x44` = `zCBspSector*` whose first member is its name (`zSTRING`) |
| `0x00530681`–`0x0053069D` | `0x011223B6` | `zCBspTree::Render`, outdoor mode: the sector ray starts at the position of the camera vob |
| `0x005306A2`–`0x0053073B` | `0x56666A98` | `zCBspTree::Render`, outdoor mode: ray from there down by `[0x00831BE8]` (= 50000.0), `push 0x60` flags, `call TraceRay`; hit polygon with flag `+0x31 & 8` (sector polygon) and (not a portal `& 3` or its material has a sector) → camera sector = `material+0x44`, then `ActivateSectorRec` (call at `0x0053084B`) |
| `0x005346F9`–`0x00534726` | `0xE20A59BA` | `zCBspSector::ActivateSectorRec`: `mov ecx,[0x008D4944]` (bspFrameCtr) … `mov [ebp+0x3C],ecx` = sector activated in this frame |
| `0x00530A8C`–`0x00530AB8` | `0x14FE26DE` | `zCBspTree::Render` end: `tree+0x88` + 1 (frame counter; copied to bspFrameCtr at the start) |
| `0x00532550`–`0x00532566` | `0xDDBA5D4B` | `zCBspTree::TraceRay` entry (`__thiscall`, 6 arguments) |
| `0x005327C1`–`0x005327C4` | `0x2BB35FE5` | `zCBspTree::TraceRay` `ret 0x18` |
| `0x0040C310`–`0x0040C328` | `0x31D65254` | `zCObject::Release`: `--[ecx+4]`, delete through vtable `+0xC` at ≤ 0 |
| `0x00556B80`–`0x00556B87` | `0xD4B3DB94` | `zCDecal::GetVisualName`: `[ecx+0x34]` material → `[+0x34]` texture → object name |
| `0x0062181E`–`0x00621835` | `0xE5B707A8` | `zCWorld::Render`: `lea ecx,[esi+0x1AC]`; `call 0x00530080` |
| `0x0042A515`–`0x0042A51B` | `0x4157F87A` | `mov ecx,[0x00AB0884]` (read of the `ogame` global; the same function calls `oCGame::WriteSavegame` at `0x0042A5CB`) |
| `0x005565A6`–`0x005565AC` | `0x8F4EB57F` | `zCDecal` constructor: stores the vtable `0x00832084` |
| `0x005F3410`–`0x005F3419` | `0xC4120A2E` | `zCTexture::HasAlpha`: `mov al,[ecx+0x34]; and eax,1` (called on the `zCTextureExchange` subobject at texture `+0x54`, so texture `+0x88` bit 0) |
| `0x005FE26B`–`0x005FE271` | `0x9E155094` | `zCVob` constructor: `mov [esi],0x0083997C` (exact class `zCVob`; every subclass constructor overwrites it with its own vtable) |
| `0x005C6B5A`–`0x005C6B60` | `0x115B2BB4` | `zCProgMeshProto` constructor: vtable `0x008329CC` |
| `0x00566E70`–`0x00566E76` | `0xAAE2A3A9` | `zCMesh` constructor: vtable `0x008322BC` |
| `0x006052AE`–`0x006052B4` | `0x18F2420C` | `zCVobLevelCompo` constructor: vtable `0x00839904` |
| `0x0061D190`–`0x0061D1A7` | `0x5338F6C6` | `zCVob::SetPhysicsEnabled`: `+0x104` bit 3 (`and dl,8`), refused while bit 4 (static) is set (`test al,0x10`) |
| `0x006CFFB0`–`0x006CFFCD` | `0x6469ED91` | `zCVob::SetStaticVob`: `+0x104` bit 4 |
| `0x00534ECC`–`0x00534ED0` | `0x3CAF5BCD` | `ActivateSectorRecIndoor`: `mov byte [eax+0x74],2` (material alpha blend function = BLEND) |
| `0x00534EDA`–`0x00534EDD` | `0xE826677C` | `ActivateSectorRecIndoor`: `mov [edx+0x3B],al` (material colour alpha byte) |
| `0x005C9CD7`–`0x005C9D21` | `0x71F69AA5` | `zCProgMeshProto::RenderStatic`: submesh count `+0xA8`, array `+0xA4`, `imul esi,esi,0x58` (stride) |
| `0x0056543D`–`0x00565440` | `0xCADC22F9` | `zCMaterial::Archive`: `mov eax,[edi+0x34]` (texture) |
| `0x005672EF`–`0x00567310` | `0x9681BFAC` | `zCMesh::DeleteAll`: polygon count `+0x34`, polygon list `+0x44` |
| `0x005C6A70`–`0x005C6AA0` | `0x752E4D3F` | `zCProgMeshProto::zCSubMesh` destructor: releases the object at `+0x00` (the submesh material; `mov ecx,[esi]` → `Release`) |
| `0x00530AC7`–`0x00530AC8` | `0x460B3072` | `zCBspTree::Render` ends in a plain `ret` (the render stub's `push ecx / call / pop ecx` relies on it) |
| `0x005C4A53`–`0x005C4A5C` | `0xC7AE1CDD` | `zCResource::CacheIn`: cache state = `[+0x4C] & 3`, 3 = cached in |
| `0x005F737A`–`0x005F739B` | `0x00924154` | `zCTexture::CacheInNamed`: texture `+0x88` bit 0 (has alpha) = texture info alpha bits (`+0x20`) > 0 - set only when the texture is cached in (`zCTexture::InitValues` `0x005F3470` clears it) |

Besides the hashes the plugin requires the exact file size (9,038,140 bytes); another size: no patch.

## Patch sites

| Address | Original | Patched | Purpose |
|---|---|---|---|
| `0x00621830` | `E8 4B E8 F0 FF` (`call zCBspTree::Render`) | `call StubRender` | stub calls the original target with `ecx` = tree, then updates the flags; all registers preserved (`pushad` / `popad`); any exception in the hook body switches the plugin off instead of unwinding into the engine |
| `0x006C5250` | `64 A1 00 00 00 00` (`mov eax,fs:[0]`, first instruction of `oCGame::WriteSavegame`) | `jmp StubSave; nop` | stub shows every hidden vob again, replays `mov eax,fs:[0]`, jumps to `0x006C5256` (`push -1`) |

Callers of `oCGame::WriteSavegame` (all covered by the entry patch): `CGameManager::Write_Savegame` (`0x0042A5CB`),
`oCGame::ChangeLevel` (`0x006C752A`, saves the old world on a level change), `oCGame::ConsoleEvalFunc` (`0x006CE57C`).

## Globals

| Address | Type | Use |
|---|---|---|
| `0x00AB0884` | `oCGame*` ogame | `+0x08` = current world (`zCSession::world`; confirmed by the in-game log: the world found through it is the one whose vobs are collected); only that world is handled (item previews in the inventory render their own world) |
| `0x008D7F94` | `zCCamera*` activeCam | `+0x920` = camera vob (same read in `zCBspTree::Render` `0x00530692`) |
| `0x008D4944` | int bspFrameCtr | set from `tree+0x88` at the start of `zCBspTree::Render`; activated sectors hold it in `+0x3C` |
| `0x00831BE8` | float | 50000.0 = length of the downward camera ray |
| `0x00832084` | vtable | `zCDecal` (stored by its constructor `0x005565A6` and `_CreateNewInstance`, `LoadVisualVirtual`, destructor) |
| `0x008329CC` | vtable | `zCProgMeshProto` (constructor `0x005C6B5A`, destructor `0x005C6C9E`) |
| `0x008322BC` | vtable | `zCMesh` (constructor `0x00566E70`, destructor `0x0056712E`) |
| `0x0083997C` | vtable | `zCVob` - exact class only (constructor `0x005FE26B`, destructor `0x005FE491`). Subclass vtables (from the run-time type information of the exe, all different): `oCNpc` `0x0083D724`, `oCItem` `0x0083C804`, `oCMOB` `0x0083D4D4`, `oCMobInter` `0x0083D58C`, `oCMobDoor` `0x0083D054`, `oCMobContainer` `0x0083CB64`, `oCMobSwitch` `0x0083CA3C`, `oCMobFire` `0x0083D19C`, `zCVobLight` `0x00839A74`, `zCMover` `0x0083A47C`, `zCTrigger` `0x0083A3FC`, `zCVobAnimate` `0x0083A1EC`, `zCVobStair` `0x00839B4C`, `zCVobSound` `0x0083ACEC`, `zCZone` `0x0083A924`, ... - none of them is ever collected |
| `0x00839904` | vtable | `zCVobLevelCompo` (static world mesh vob; allowed as an ancestor, never collected) |

## Layouts

| Class | Offset | Field | Evidence |
|---|---|---|---|
| `zCObject` | `+0x04` | reference count | `zCObject::Release` `0x0040C310` |
| `zCObject` | `+0x10` | object name `zSTRING` (data `+0x18`, length `+0x1C`) | `GetVisualName` of `zCProgMeshProto` `0x005C7130` / `zCDecal` use `GetObjectName`; zSTRING = {vtbl, alloc, data `+8`, length `+0xC`, res} |
| `zCWorld` | `+0x24` | global vob tree root `zCTree<zCVob>` {parent, firstChild `+4`, next `+8`, prev `+0xC`, data `+0x10`} | `zCWorld::DisposeVobs` `0x00623960` (default root `this+0x24`), `zCVob::RemoveVobFromGlobalVobTree` `0x00601FF0` |
| `zCWorld` | `+0x1AC` | embedded `zCBspTree` | `zCVob::GetSectorNameVobIsIn` `0x00600AE0`, call site `0x00621824` |
| `zCBspTree` | `+0x40` / `+0x48` | sector array / count | `zCBspTree::ConnectMaterialsToSectors` `0x00538AA0` |
| `zCBspTree` | `+0x58` | mode (1 = outdoor) | `zCBspTree::Render` `0x00530080` branch, `AddVobsToRenderListSubtree` `0x0052EA40` |
| `zCBspTree` | `+0x88` | frame counter | `zCBspTree::Render` start / end (`0x00530AB2`) |
| `zCBspSector` | `+0x00` | name `zSTRING` | `GetSectorNameVobIsIn` returns the sector pointer as `zSTRING*`; `ConnectMaterialsToSectors` compares `sector+4` (the string body) with the material name |
| `zCBspSector` | `+0x24` / `+0x2C` | portal polygon array / count | `ActivateSectorRec` / `ActivateSectorRecIndoor` portal loop |
| `zCBspSector` | `+0x3C` | frame of the last activation | `ActivateSectorRec` `0x00534722`, `ActivateSectorRecIndoor` |
| `zCPolygon` | `+0x18` | material | everywhere above |
| `zCPolygon` | `+0x31` | flags: bits 0–1 portal, bit 3 sector polygon | `zCBspTree::Render` `0x005306F6`–`0x005306FE`, `RenderSector` `0x00534510` |
| `zCMaterial` | `+0x44` / `+0x48` | sector front / back (portal material `P:`: both sides; sector material `S:`: both the same) | `ConnectMaterialsToSectors`; `ActivateSectorRec` uses `+0x48` as the sector behind a portal (0 = outdoor) |
| `zCVob` | `+0x24` | own node in the global vob tree (0 after removal) | `RemoveVobFromGlobalVobTree` sets it to 0 |
| `zCVob` | `+0x3C` | trafo object → world (row major; position `[3] [7] [11]`) | `zMAT4::GetTranslation(vob+0x3C)` in `AddVobsToRenderListOutdoor` / `zCBspTree::Render` |
| `zCVob` | `+0x7C` / `+0x88` | world bbox min / max | `zCVob::CalcGroundPoly` `0x0061ACD0` (centre of the bbox) |
| `zCVob` | `+0xB8` | home world | `zCWorld::RemoveVob` `0x00624B70` (`[vob+0xB8] == this`) |
| `zCVob` | `+0xBC` | ground polygon | written by `zCVob::CalcGroundPoly` (ray down from the bbox centre; called from `UpdateVobTreeBspDependencies`, `EndMovement`, `CompileWorld`) |
| `zCVob` | `+0xC8` | visual | `AddVobsToRenderListOutdoor` `0x0052E519` |
| `zCVob` | `+0x104` bit 0 | show visual | `AddVobsToRenderListOutdoor` `0x0052E529` |
| `zCDecal` | `+0x34` | material (`+0x34` texture) | `zCDecal::GetVisualName` `0x00556B80` |
| `zCVob` | `+0x104` bit 3 / bit 4 | physics enabled / static vob | `SetPhysicsEnabled` `0x0061D190`, `SetStaticVob` `0x006CFFB0` |
| `zCMaterial` | `+0x34` | texture | `zCMaterial::Archive` `0x0056543D` |
| `zCMaterial` | `+0x38` / `+0x3B` | colour (BGRA) / its alpha byte | `zCMaterial::Archive` (archived as colour), `ActivateSectorRecIndoor` fades portal materials through `+0x3B` |
| `zCMaterial` | `+0x74` | alpha blend function (signed byte): 0 MAT_DEFAULT, 1 NONE, 2 BLEND, 3 ADD, 4 SUB, 5 MUL, 6 MUL2 | `zCMaterial::Archive` writes it as an enum whose name list starts `MAT_DEFAULT NONE BLEND ADD SUB MUL`; values 5/6 as used by `zCRnd_D3D::DrawPolySimple` |
| `zCTexture` | `+0x00` | `zCResource` base: cache state `[+0x4C] & 3` (3 = cached in) | `zCResource::CacheIn` `0x005C4A50`; constructor `0x005DC470` clears the bits |
| `zCTexture` | `+0x88` bit 0 | has alpha (valid once cached in) | `zCTexture::HasAlpha` on the subobject `+0x54` (`[+0x34]`), set by `CacheInNamed` `0x005F737A` |
| `zCProgMeshProto` | `+0xA4` / `+0xA8` | submesh array / count, stride `0x58` | `RenderStatic` `0x005C9CD7`–`0x005C9D20` |
| `zCSubMesh` | `+0x00` | material | submesh destructor `0x005C6A70` releases it |
| `zCMesh` | `+0x34` / `+0x44` | polygon count / polygon pointer list | `zCMesh::DeleteAll` `0x005672EF`–`0x00567310` |

## Which vobs are collected

A vob is collected when all of these hold (`Consider` / `Scan` in the source):

1. its ground polygon (`+0xBC` → `+0x18` → `+0x44`) lies in a sector of this world's sector list;
2. its vtable is exactly `zCVob` `0x0083997C` (never a subclass: NPCs, items, mobs, lights, triggers, movers, ...);
3. physics is off (`+0x104` bit 3);
4. every ancestor in the global vob tree is a plain `zCVob` without physics or the `zCVobLevelCompo` (children of
   mobs, movers, NPCs move with them);
5. its visual is a `zCProgMeshProto`, `zCMesh` or `zCDecal` (vtable compare; models, morph meshes, particle effects and
   others are never touched);
6. `Mode=alpha`: a decal, or a mesh with at least one material that is alpha-blended (`+0x74` in 2..6), translucent
   (`+0x3B` < 255) or whose texture has alpha (`+0x88` bit 0). A texture that is not cached in yet is undecided: the vob
   is handled like an alpha vob until a rolling re-check (256 per frame) decides it; decided opaque = shown again and
   left alone. `Mode=all`: no further test. `Mode=list`: the visual
   name is in `Visuals`;
7. its show-visual bit is set at collection time.

A collected vob is left alone from then on when someone else changes its show-visual bit, or when its position moves by
more than 1 cm (rolling check of 128 vobs per frame).

## Functions called

| Address | Function | Use |
|---|---|---|
| `0x00532550` | `int __thiscall zCBspTree::TraceRay(const zVEC3& start, const zVEC3& end, int flags, zVEC3& hit, zCPolygon*& poly, zCArray<zCVob*>* vobs)`, `ret 0x18` | camera sector when the engine's own sector pass did not run (same ray and flags as `0x005306E0`); with `Diag=1` up to 9 calls for each of the first 100 collected vobs (measurement only) |
| `0x0040C310` | `int __thiscall zCObject::Release()` | drops the reference the plugin holds per collected vob |
| `0x00530080` | `zCBspTree::Render` | called through the original call target (not by address); its sector pass counts only when `+0x88` advanced during the call AND bspFrameCtr equals the value `+0x88` had before it |
