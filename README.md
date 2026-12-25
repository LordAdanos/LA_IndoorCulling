# LA_IndoorCulling

Union plugin for **Gothic 2: Night of the Raven 2.6 fix** that keeps indoor decoration inside its rooms. With renderer
replacements, decoration of indoor rooms shows through floors, walls and the ground above them - for example the
cobwebs of the Khorinis sewers stick out of the harbour paving. The original renderer never shows them there: it draws
the decoration of a room (sector) only while the camera is in that room or looks into it through a doorway (portal).
The plugin applies the same rule by switching the per-object "show visual" flag, so every renderer - the original one
and any renderer replacement that respects that flag - shows the same.

Version: see `CHANGELOG.md`. LA_IndoorCulling grew out of an unreleased cobweb-only build (LA_SectorWebs); its
behaviour is still available as `Mode=list`.

## How it works

Details in `doc/ANALYSE.md`, addresses in `doc/ADDRESSES.md`.

1. When a world starts, the plugin collects the static decoration objects that stand in an indoor room (the room of the
   polygon below the object, the same relation the game uses for "which room is this object in"). Which ones depends on
   `Mode`:
   - `alpha` (default): objects with see-through parts (alpha-tested or alpha-blended materials or textures: cobwebs,
     cloth, plants, grates, glass) and decals. These are the ones that show through floors and walls.
   - `all`: every static decoration object in indoor rooms - exactly the game's own rule.
   - `list`: only the visuals named in `Visuals` (the cobwebs by default).
2. Never touched: characters, items, doors, levers, chests and other interactive objects, lights, triggers, movers,
   objects with physics, objects attached to anything that can move, animated models, particle effects - and anything
   outdoors.
3. After the game's world pass of every frame it shows exactly those collected objects whose room the game made visible
   in that frame and hides the others. If a renderer replacement skips the game's own room pass, the plugin uses the
   camera's room (and, by default, the rooms next to it) instead; if the camera cannot be determined, nothing is hidden.
4. It only switches the per-object "show visual" flag - never the model, the position or anything else. An object whose
   flag is changed by a script or another plugin, or that is moved, is left alone from then on.
5. Before the game writes a savegame (menu save, level change) every hidden object is shown again, so nothing of this
   ends up in a savegame.

The plugin is guarded by FNV-1a hashes of 29 code ranges it relies on (Steam `Gothic2.exe`, 9,038,140 bytes), the
file size and the original bytes of its two patch sites. On any mismatch it patches nothing and writes the reason to
`LA_IndoorCulling.log`.

## Who is this for / limitations

- Players using a renderer replacement that shows indoor decoration through floors, walls or the ground.
- With the original renderer nothing visible changes (it already hides them; at most a one-frame delay when a room
  becomes visible).
- A renderer replacement must respect the per-object "show visual" flag at runtime. Renderers that read it only once
  when the world loads will not see the change.
- Hidden objects also cast no shadow while their room is not visible.
- Only the Steam `Gothic2.exe` 2.6 fix is supported (code check); other executables are left unpatched.

## Requirements

- Gothic 2 Night of the Raven 2.6 fix (Steam `Gothic2.exe`, 9,038,140 bytes), 32-bit.
- **Union 1.0m** (plugin host that loads the DLL from `System\Autorun`).
- No Visual C++ Redistributable needed: the DLL is built with `/MT` (static CRT).

## Install / uninstall

Copy `release\LA_IndoorCulling.dll` and `release\LA_IndoorCulling.ini` to `<Gothic II>\System\Autorun\`.
Uninstall: delete both files (and `LA_IndoorCulling.log`). Savegames are not affected either way.

## INI switches (`LA_IndoorCulling.ini`, section `[LA_INDOORCULLING]`)

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | master switch; 0 = load, check the code, patch nothing |
| `Mode` | `alpha` | `alpha` = see-through decoration and decals, `all` = every static decoration object, `list` = `Visuals` only |
| `Visuals` | `NW_CAVEWEBS_V201,NW_MISC_SPIDERWEBS_01,DECAL_MISC_SPIDERWEBHANG,OWDISPIDERWEB*` | `Mode=list`: visual names (extension optional, trailing `*` = prefix) |
| `Source` | 0 | 0 = the game's own room visibility when it ran this frame, else the camera's room; 1 = always the camera's room |
| `NeighbourSectors` | 1 | camera-room rule: also show the rooms that share a doorway with the camera's room |
| `Log` | 0 | 1 = write `LA_IndoorCulling.log`; 0 = no log file unless the plugin cannot start |
| `DryRun` | 0 | 1 = only find and log, never hide |
| `Diag` | 0 | 1 = log the first 100 collected objects and every change of the visible count (turns the log on) |
| `DiagMaxLines` | 400 | maximum number of Diag lines |

## Change channel for other modules (v1.1)

Other code in the game process (for example a renderer replacement) can follow every switch the plugin makes, without
reading the "show visual" bit of every object every frame. The interface is a plain C header,
`include/la_ic_show_channel.h`, with a stable ABI (version 1). It needs no Union or SDK headers.

- The DLL exports `LA_IndoorCulling_GetShowChannel(uint32_t abi)` (`__cdecl`, undecorated name). It returns a
  pointer to a read-only block for ABI 1, and `NULL` for any other version. Find it with
  `GetModuleHandleA("LA_IndoorCulling.dll")` and `GetProcAddress`. The block stays valid until the process ends,
  because the DLL is never unloaded.
- The block holds a header (magic `LAIC`, ABI, size, capacity, state, generation, write count, frame) and a ring of
  8,192 entries `{object address, written value}`. There is one entry per write the plugin makes, including the
  restores before a savegame.
- Reading: the helper `LA_IC_Poll` in the header copies the new entries and is safe from any thread. It returns
  `RESYNC` when the reader fell 8,192 or more entries behind, or when the generation changed. The generation changes
  before the plugin lets go of the objects it holds (world change, savegame load, fail-safe), so after a change the
  old addresses may no longer exist. It returns `INACTIVE` while the plugin is off.
- The entries are hints. Scripts and other plugins change the same bit without publishing anything. A reader must
  check each address against its own object list before it touches it, and it should keep its own slower full check.
- Cost for the plugin: one 8-byte store and one atomic increment per switch, and 64 KB of memory. Nothing changes when
  no reader is present.

## Log

`LA_IndoorCulling.log` next to the DLL (with `Log=1` or `Diag=1`): load line with the code check, one line per collected
world (how many objects of which kind, why others were skipped, per room), savegame restores, and a summary at exit
with the measured cost per frame. If the plugin cannot start, the reason is written even with `Log=0`.

## Build

`build.bat` (Visual Studio 2019 or newer with the C++ x86 tools) produces `build\LA_IndoorCulling.dll` (32-bit, static
CRT) and `build\laic_harness.exe`. `build.bat dll` builds the DLL only. Copy the DLL to `release\` and record its
SHA-256 in `CHANGELOG.md`.

## Tests

`test\run_tests.ps1 -GameDir <Gothic II folder>` maps `Gothic2.exe` read-only into a test process (the game is never
started): code hashes and byte checks, both patch sites (patch, restore, foreign bytes refused), the name list, the room
logic on hand-built worlds in the game's memory layout (room pass, camera room, neighbours, savegame restore, objects
leaving the world, reference counts, foreign changes), the three modes with every excluded kind of object, edge cases
(ini parsing, textures not loaded yet, broken counts and pointers, moved objects, unknown camera), the two assembler
stubs (registers, stack), and the change channel (every write published, generation, overflow, a writer/reader thread
stress test). In-game test: `doc\INGAME_TEST.md`.

## Support

Please open a GitHub Issue and attach `LA_IndoorCulling.log` (with `Log=1`, or `Diag=1` for more detail).

Developed with AI assistance; tested by the author.

## Files

| File | Content |
|---|---|
| `src/la_indoorculling.cpp` | the whole plugin |
| `src/la_exe_image.h` | test-harness loader (maps `Gothic2.exe`) |
| `include/la_ic_show_channel.h` | change channel for other modules (C header, ABI 1) |
| `release/` | ready-to-use DLL and INI (hashes in `CHANGELOG.md`) |
| `doc/ANALYSE.md`, `doc/ADDRESSES.md`, `doc/INGAME_TEST.md` | analysis, addresses, in-game test |
| `test/` | harness and test runner |

## License

MIT, Copyright (c) 2026 LordAdanos (`LICENSE`). Own code; no third-party code. Union is only named as environment.
