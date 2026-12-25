# Changelog

## v1.1 – 2026-12-25

- **Change channel** (new): every "show visual" switch the plugin makes is also published for other modules in the
  game process. Public C header `include/la_ic_show_channel.h`, stable ABI 1, export
  `LA_IndoorCulling_GetShowChannel`. The block has magic, ABI, size, capacity, state (active / dry run), generation,
  write count and frame, followed by a ring of 8,192 `{object, value}` entries. There is one writer (the game thread),
  and readers on any thread use `LA_IC_Poll`. The generation changes before the held objects are let go (world
  change, rescan, indoor world mode), on fail-safe and on unload.
- **Fix:** the plugin switched itself off when a camera plugin that redirects a call
  (`0x0053069D`) inside a checked code range was loaded first. That call is no longer part of the code check (29 ranges instead of 28).
- Ini switches accept words: `1`, `on`, `yes` and `0`, `off`, `no`. Anything else uses the default.
- No new engine access, no new patch site.
- The block is zero-initialised memory: the DLL grows by 1 KB, not 64 KB.

Tests (no game start, `test\run_tests.ps1`): `fingerprint` 0/29 ranges differ (20/20 byte checks), `patchcheck` 11/11,
`names` 19/19, `logic` 28/28, `modes` 87/87, `edge` 42/42, `stubs` 7/7, `channel` 35/35 (thread stress: 3,000,000
writes, 0 wrong entries accepted). In-game: 8 game starts with a renderer replacement that reads the change channel (harbour street and a cave), no error,
no resync; 26-34 µs per frame on average. Not repeated in the game for v1.1: saving, changing the level, and loading
together with such a plugin. See `doc\INGAME_TEST.md` section 4.

| File | Bytes | SHA-256 |
|---|---|---|
| `release\LA_IndoorCulling.dll` | 183808 | `F295B53DC2AC8C66B4723F0E882D50EA80CC1FE632469D2EC5B1528FE9338066` |
| `release\LA_IndoorCulling.ini` | 3040 | `0276604512705CD732DF34E8DF5E625AAF8A9A899CC3CFC8800E45E4D01BA3D8` |

## v1.0 – 2026-11-25

First release of LA_IndoorCulling. It grew out of an unreleased cobweb-only build (LA_SectorWebs v1.0/v1.1, never
published) that hid a fixed list of cobweb visuals; that behaviour is kept as `Mode=list`.

- **Mode** (new, default `alpha`): which static decoration in indoor sectors follows the game's sector visibility.
  `alpha` = visuals with alpha-tested / alpha-blended materials or textures, and decals; `all` = every static decoration
  vob (the engine rule); `list` = the `Visuals` names.
- Only plain `zCVob` objects without physics whose ancestors are static too, with a static mesh or decal visual. Never
  NPCs, items, mobs (doors, levers, chests), lights, triggers, movers, animated models or particle effects.
- After every `zCBspTree::Render` (call site `0x00621830`) the "show visual" bit of each collected vob follows the
  sector activation of that frame (`zCBspSector +0x3C`). If the engine's sector pass did not run (counter not advanced or
  bspFrameCtr not matching), the camera's sector and, with `NeighbourSectors=1`, the sectors one portal away are used;
  an unknown camera hides nothing. One decision per sector and frame.
- Textures not cached in yet (their has-alpha flag is not valid) are decided later by a rolling re-check.
- A rolling check per frame releases everything when the world's vobs go (savegame load, level change), leaves vobs
  alone that someone else changed or that moved.
- `oCGame::WriteSavegame` (`0x006C5250`) entry: every hidden vob is shown again before the world is written.
- Any exception in a hook switches the plugin off and shows everything again; the DLL pins itself (no unload while a
  hook could run). Outside the outdoor world mode nothing is held or hidden.
- `Log` (default 0): no log file - except the reason when the plugin cannot start. `Diag=1` turns the log on.
- Code check: 28 ranges (Steam `Gothic2.exe`, 9,038,140 bytes), the file size and the original bytes of both patch sites.

Tests (no game start, `test\run_tests.ps1`): `fingerprint` 0/28 ranges differ (20/20 byte checks), `patchcheck` 11/11, `names` 19/19, `logic` 28/28, `modes` 87/87, `edge` 36/36, `stubs` 7/7.
In-game: see `doc\INGAME_TEST.md`.

| File | Bytes | SHA-256 |
|---|---|---|
| `release\LA_IndoorCulling.dll` | 182784 | `41F41C233DE879D9718A36A86F5EF40B542623CACA70C3FF0305BA8F4E960B60` |
| `release\LA_IndoorCulling.ini` | 3029 | `FEE03E5F532816354AA6BAD3968A5D0221A0FEDB441601623E612B01E87683EC` |
