# Changelog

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
