# In-game test LA_IndoorCulling

Needs: a Gothic II installation (Steam 2.6 fix) with Union that you may start. Use a copy of the game folder, never your
only installation.

Install the plugin (`release\LA_IndoorCulling.dll`, `release\LA_IndoorCulling.ini`) into
`<Gothic II folder>\System\Autorun\` and set `Log=1` (or `Diag=1`) in the ini. With `DryRun=1` the plugin finds and logs
everything but never hides anything (the "before" picture). Uninstall: delete `LA_IndoorCulling.dll`,
`LA_IndoorCulling.ini`, `LA_IndoorCulling.log`.

## 1. What to check in the log

1. `LA_IndoorCulling v1.1 loaded. ... code check ok (29 ranges)` and `active, Mode=alpha, ...` - otherwise another patch
   changed that code (`DIFFERS ...` / `bytes differ` names the place; the plugin then stays off and writes this even
   with `Log=0`).
2. When the world starts: `scan #1 (N ms, Mode=...)`: how many objects were collected, of which kind, why the others
   were skipped (not a plain decoration object, moving parent, visual type, not alpha, ...) and per room.
3. With `Diag=1`: `frame N: source engine sector pass, K of M collected vobs visible` whenever K changes - 0 on the
   harbour street, more when entering the sewer, a cave or a house.
4. On every save: `savegame: N hidden vobs shown again before writing`.
5. At exit: `at exit: N vobs managed (U still undecided), L of them with a Visuals name` and the summary with the
   per-frame cost.

## 2. Results of the author's runs

Vanilla NEWWORLD, savegame near the harbour, Union 1.0m + SystemPack 1.8, notebook CPU. Positions: harbour street above
the sewer, inside the sewer, a cave (east), a house in the upper town.

| Mode | collected at scan | managed at exit | scan | per frame (average / max) |
|---|---|---|---|---|
| `alpha` | 3,900 (1,272 decals, 2,628 meshes; 2,146 of them undecided) | 2,099–2,183 (106–190 still undecided) | 11–20 ms | 31–36 µs / 0.3–0.7 ms |
| `all` | 4,680 (1,272 decals, 3,408 meshes) | 4,680 | 11 ms | 19 µs / 0.23 ms |
| `list` | 721 (the cobwebs) | 721 | 18 ms | 9 µs / 0.27 ms |

- Never collected: 5,364 objects in rooms that are not plain decoration (characters, items, mobs, lights, triggers,
  ...), 76 attached to a moving object, 343 with another visual type (models, particle effects, ...).
- `Mode=alpha` covers all 721 cobwebs of the `list` mode.
- Undecided objects (textures not loaded yet) are decided while the game runs: 238 turned out alpha, about 1,750 opaque
  (shown again and left alone).
- Harbour street: the game's room pass makes no indoor room visible: 0 objects visible (the original renderer draws none
  of them there). Sewer / cave / house: the game activates the room and the next ones through doorways; the plugin shows
  exactly those (9 to 48 objects in the logged frames).
- Each run started by loading a savegame: the objects are collected after the load.

## 3. Runs worth doing

- **Renderer replacement, harbour / cave / house:** with `DryRun=1` and then `DryRun=0`: indoor decoration must not show
  through floors, walls or the ground; inside the room it must be there.
- **Enter / leave a room several times:** the visible count must go up when entering (and when looking in through the
  entrance with `Source=0`) and back to 0 outside.
- **Save / load:** save outside (objects hidden), quit, remove the plugin, load: everything indoors must be visible
  (nothing was saved hidden). With the plugin, the log shows `savegame: N hidden vobs shown again`.
- **Original renderer:** with and without the plugin the picture must be the same (at most one frame of delay when a
  room becomes visible).
- **`Mode=all`** if decoration without see-through parts still shows through somewhere.

## 4. v1.1 (change channel)

Done on 2026-12-25 (vanilla NEWWORLD savegame, `Mode=alpha`, notebook CPU, 4 starts on the harbour street and 4 in a cave,
with a renderer replacement that reads the channel): code check ok (29 ranges), 3,546 objects collected in 7-12 ms, 2,079-2,278
managed at exit, 26-34 us per frame on average (0.27-0.94 ms at most). The reader attached every time, took 4,871-5,073
entries, no resync, no error.

Still open: the rest of the list below (saving, level change, `DryRun=1`, `Enabled=0`, overflow with `Mode=all`) and a start together with
such a plugin. Only the harness has covered these so far.

1. **Unchanged behaviour:** repeat sections 1 and 3 with v1.1 (harbour street, sewer, cave, house, save / load). The
   log lines and the visible counts must match v1.0, and the summary's per-frame cost must stay within the v1.0 values
   (31-36 us average for `Mode=alpha`).
2. **Export present:** `dumpbin /exports LA_IndoorCulling.dll` lists `LA_IndoorCulling_GetShowChannel` (checked on
   the build). In the game, a reader module must get a non-`NULL` pointer with magic `LAIC`, ABI 1, and state
   `active` once the plugin is active.
3. **Entries match the writes:** with a reader that counts entries, walk from the harbour street into the sewer and
   back. The number of entries must equal the growth of `flag writes` in the summary line (every write published, no
   others). Every address must be one of the collected objects (Diag list).
4. **Save:** a menu save publishes the restores (value 1) before the savegame is written; the next frame publishes the
   hides again.
5. **Generation:** loading a savegame and changing the level must each move the generation by at least one before the
   new scan. The reader must report `RESYNC` once and then continue.
6. **DryRun=1:** state shows dry run and nothing is published.
7. **Enabled=0 / code check differs:** the export still answers, state stays 0 (inactive), and the reader falls back.
8. **Ring overflow:** with `Mode=all` in a large indoor area (4,680 objects), a reader polling only every few seconds
   must get `RESYNC`, never wrong entries.
