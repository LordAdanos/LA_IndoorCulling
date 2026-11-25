# In-game test LA_IndoorCulling

Needs: a Gothic II installation (Steam 2.6 fix) with Union that you may start. Use a copy of the game folder, never your
only installation.

Install the plugin (`release\LA_IndoorCulling.dll`, `release\LA_IndoorCulling.ini`) into
`<Gothic II folder>\System\Autorun\` and set `Log=1` (or `Diag=1`) in the ini. With `DryRun=1` the plugin finds and logs
everything but never hides anything (the "before" picture). Uninstall: delete `LA_IndoorCulling.dll`,
`LA_IndoorCulling.ini`, `LA_IndoorCulling.log`.

## 1. What to check in the log

1. `LA_IndoorCulling v1.0 loaded. ... code check ok (28 ranges)` and `active, Mode=alpha, ...` - otherwise another patch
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
