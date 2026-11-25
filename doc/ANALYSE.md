# Analysis

Addresses and evidence: `ADDRESSES.md`. In-game results: `INGAME_TEST.md`.

## 1. How the original renderer hides indoor decoration

In an outdoor world (`zCBspTree +0x58 == 1`, e.g. NEWWORLD) `zCBspTree::Render` (`0x00530080`) works per frame:

1. **Camera room.** A ray from the camera vob's position straight down (50000 units, flags `0x60`, `TraceRay`
   `0x00532550`). If it hits a sector polygon (`zCPolygon +0x31` bit 3) whose material belongs to a sector
   (`zCMaterial +0x44`), the camera stands in that room and `zCBspSector::ActivateSectorRec` (`0x005345E0`) starts there;
   otherwise the camera is outdoors.
2. **Outdoor leaves.** `RenderOutdoor` (`0x0052F490`) walks the BSP in the frustum and collects vobs per leaf
   (`zCBspBase::AddVobsToRenderListOutdoor`, `0x0052E4D0`). A vob whose ground polygon (`zCVob +0xBC`) lies in a room
   (`poly +0x18 → material +0x44 ≠ 0`) is **skipped** there, as is a vob without "show visual" (`+0x104` bit 0).
3. **Rooms through portals.** For every portal polygon that is visible on screen, `ActivateSectorRec` recurses into the
   room behind it (`material +0x48`), marks it as activated in this frame (`zCBspSector +0x3C = bspFrameCtr`) and adds
   that room's vobs (`zCBspLeaf::AddVobsToRenderListOutdoor`, `0x0052E840`, only vobs whose ground polygon is in exactly
   this room and whose screen box touches the portal).

So a cobweb in the sewer beneath the harbour is drawn by the original renderer only when the camera is in the sewer or
looks into it through an entrance. Its mesh may well reach above the street level - the original renderer simply never
draws it from the street.

The vob → room relation is the same one the game uses for `zCVob::GetSectorNameVobIsIn` (`0x00600AE0`, e.g. for "is the
player in my room" of the portal room manager): the ground polygon found by `zCVob::CalcGroundPoly` (`0x0061ACD0`, ray
down from the centre of the vob's bounding box).

## 2. Why renderer replacements show them (and more than cobwebs)

A renderer replacement that draws every vob whose "show visual" bit is set (and decides visibility only by frustum and
distance) has no room test. Cobwebs placed in the sewer just below the street, whose bounding box reaches above the
street surface, then stick out of the paving. The webs are vobs (mesh vobs `NW_CAVEWEBS_V201`, `NW_MISC_SPIDERWEBS_01`;
decal vobs `DECAL_MISC_SPIDERWEBHANG`, `OWDISPIDERWEB*`), not part of the world mesh.

The same applies to every piece of indoor decoration: the original renderer hides all of it while its room is not
visible. Opaque objects are usually covered by the walls and floors around them; the ones that show through are those
with see-through parts (alpha-tested or alpha-blended materials: cobwebs, cloth, plants, grates, glass) and decals,
because their quads often reach through the room's walls. Hence the default `Mode=alpha`; `Mode=all` applies the full
engine rule to every static decoration vob, `Mode=list` keeps the original cobweb-only behaviour of the unreleased
predecessor (LA_SectorWebs).

Vanilla NEWWORLD (23,709 vobs, 154 sectors): 10,464 vobs stand in indoor sectors; 5,364 of them are not plain `zCVob`
(NPCs, items, mobs, lights, triggers, ...), 76 hang below a moving vob, 343 have no static mesh / decal visual.
`Mode=all` collects 4,680 vobs in 152 sectors; `Mode=alpha` 3,900 at the scan (1,272 decals, 2,628 meshes, 2,146 of
them still undecided because their textures were not loaded yet), about 2,100-2,200 remain after the textures are
decided; `Mode=list` 721 (all of them are also covered by `Mode=alpha`).

## 3. What the plugin does

- At the first frame of a world it walks the global vob tree once and keeps every static decoration vob whose ground
  polygon lies in a room (sector known to this world) and whose "show visual" bit is set; which ones depends on `Mode`
  (rules in `ADDRESSES.md`, "Which vobs are collected"). Never NPCs, items, mobs, lights, triggers, movers, vobs with
  physics, children of moving vobs, models, morph meshes or particle effects.
  For each it takes one reference (`zCObject +0x04`), so the pointer stays valid even when the world unloads it; the
  reference is released with the game's own `zCObject::Release` when the vob leaves the world.
- After every `zCBspTree::Render` (call site `0x00621830`):
  - if the engine's sector pass ran in this frame (`tree +0x88` advanced during the call and bspFrameCtr holds the value
    of this pass): visible = room activated in this frame. This is exactly the original rule (camera room, rooms seen
    through portals);
  - if a renderer replacement skipped it: visible = camera room (same ray as step 1) or, with `NeighbourSectors=1`,
    a room one portal away.
  If the camera or its ray is unavailable the state is unknown and nothing is hidden.
  The plugin writes only the show-visual bit and only when the wanted state changes. The decision is made once per
  sector and frame; a rolling check (128 vobs per frame) catches vobs that left the world, moved or were changed by
  someone else.
- `Mode=alpha`: a texture's has-alpha flag is only valid once the texture is cached in. Vobs whose textures are not
  cached in yet are handled like alpha vobs (hidden while their room is not visible, as the original renderer does); a
  rolling re-check (256 per frame) decides them as soon as their textures are loaded - opaque ones are then shown again
  and left alone.
- Before `oCGame::WriteSavegame` (`0x006C5250`: menu save, level change, console save) every hidden vob is shown again,
  so the saved world is untouched; the next frame hides them again.
- A vob whose bit was changed by someone else (a script or another plugin) is left alone from then on.
- Item previews in the inventory render their own world; those calls are ignored (only `ogame +0x08` counts).

## 4. Limits

- One frame of delay: the state computed after frame N is drawn in frame N+1 (renderer replacements usually draw after
  the engine pass, so in practice they see the current state). With the original renderer this can hide a web for one
  frame when its room becomes visible.
- Shadows / reflections of a hidden web disappear with it (the vob is not drawn at all while its room is not visible).
- With the camera-room rule (renderer replacements that skip the engine pass) webs in a room seen through a door two or
  more rooms away stay hidden until the camera gets closer.
- Only vobs whose ground polygon lies in a room are handled; a listed visual outdoors is never touched.
- Only the Steam `Gothic2.exe` 2.6 fix (code check).
- Cost: the scan takes 10-20 ms once per world; the per-frame update is measured in the summary line
  (`INGAME_TEST.md`).
