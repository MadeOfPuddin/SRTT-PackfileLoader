# SRTT Packfile Loader

A mod loader for **Saints Row: The Third** (Steam or GOG, DX10/DX11 mode). Drop
mod packfiles (`.vpp_pc`) into a `mods` folder and they load on top of the
game, the official patches and the DLC, without touching any game file.

When several mods change the same table, sound bank, texture pack or string
table, the loader **merges** them instead of letting one mod hide the others.

- Mods live in `<game>\mods\` and are removed by deleting them.
- Game tables (`.xtbl`) are merged entry by entry, so a mod only has to
  contain what it changes. Mods can also delete entries, fields and list
  items.
- `.asm_pc` files are merged by container, and container sizes are fixed
  up automatically when a mod replaces a `.str2_pc`. Most new `.str2_pc`
  files need no `.asm_pc` at all, and entries can also be written as XML.
- Sound banks are merged too, events by object and audio sound by sound, so
  several mods can add to the same bank.
- Texture packs (`.cpeg_pc` + `.gpeg_pc`) are merged by texture, so several
  mods can add or change textures in the same peg.
- Mods can add or change in-game text in all languages with plain text
  files.
- Together with the SRTT Limit Adjuster, mods can also **add** cars,
  weapons, effects and more in any number. Without it, mods that replace or
  merge things and small additions work (see "Without the Limit Adjuster").
- Everything the loader does is written to `PackfileLoader.log`.

## Requirements

- Saints Row: The Third, Steam or GOG version, started in **DX10/DX11 mode**
  (`SaintsRowTheThird_DX11.exe`). The loader checks the game's code before
  changing anything: in DX9 mode (`SaintsRowTheThird.exe`) or with any
  other game build it does nothing except write "UNSUPPORTED GAME EXE" to
  its log.
- [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
  (`dinput8.dll` in the game folder, tested with 9.7.1).
- Recommended:
  [SRTT Limit Adjuster](https://github.com/MadeOfPuddin/SRTT-LimitAdjuster)
  1.0.0 or newer. You need it for bigger mods and for mods that add cars,
  weapons or effects.

## Installation

1. Install the Ultimate ASI Loader: put its `dinput8.dll` in the game
   folder (the folder holding `SaintsRowTheThird_DX11.exe`).
2. Recommended: install the SRTT Limit Adjuster. Put its `LimitAdjuster.asi`
   and `LimitAdjuster.ini` in the game folder too.
3. Copy everything inside `game_folder\` from this download into the game
   folder: `PackfileLoader.asi` and the empty `mods\` folder. The loader has
   no settings.
4. Start the game once and look at `PackfileLoader.log` in the game
   folder. It should list the mods it found.

`PackfileLoader.asi` can also be in the ASI loader's `scripts\` or
`plugins\` folder. The `mods\` folder and the log always stay in the game
folder.

## Using mods

Put mod packfiles (`*.vpp_pc`) into `<game>\mods\` while the game is
closed. To uninstall a mod, delete its file. A mod can also be an unpacked
folder (`mods\my_mod\`). It works like `my_mod.vpp_pc`, which is handy while
making or editing one (see [MODDING.md](MODDING.md)).

- **Load order is alphabetical** by file name. When two mods contain the
  same file and it can't be merged, the first mod wins. You can set your own
  order, see [Load order](#load-order).
- **Tables, sound banks, texture packs and strings are merged** from all
  mods. If two mods set the same value differently, the first mod wins and
  the log says `CONFLICT` with the exact place.
- Loose game files right in the game folder or in its `update\` folder
  override everything, including mods. The log warns when that hides a mod's
  file. Only loose `.asm_pc` and `.str2_pc` files are merged with the mods.

The merged results are kept in the `mods_cache` folder. If no mod changed since
the last start, they are used again. Otherwise only what the change affects is
merged again. The first start, and the first one after an update of the loader,
merges everything and takes longer with many mods. Don't edit the folder. If
something looks out of date, delete it while the game is closed, and the next
start makes it again.

### Load order

To choose which mod wins, make a text file `mods\load_order.txt` with one mod
per line. The one at the top wins:

```
; my order
my_favourite_mod
another_mod
*
big_overhaul
```

- Write the names without `.vpp_pc`. Unpacked folders work the same way.
- `*` stands for all mods that aren't listed, in alphabetical order. Mods
  below it lose to all others. Without a `*`, mods that aren't listed come
  after the listed ones.
- Text after a `;` is a comment.
- The log lists the mods in the order used, and warns about names that don't
  match a mod.

You only need this when the log has a `CONFLICT` you want to go the other way.
Most changes are merged, whatever the order.

## What the Limit Adjuster does

The loader only loads and merges files. Everything that changes the game's
own limits and rules is in the Limit Adjuster and its ini: vehicle, weapon
and sound limits, room for more animations and cloth physics files, slots
for added cars and weapons, a plus in the menus on items from mods, and
vehicles that crush cars. At every start the loader counts what your mods
need, and the Limit Adjuster raises its limits to fit.

## Without the Limit Adjuster

The loader then raises only the number of packfiles the game can load. All
other limits stay as they are in the game, so your mods share the room the
game has left:

- **Works:** mods that change or replace what is in the game, and merging
  them. Together they can hold about 2,000 files and add about 320 KB of
  textures to the menus and HUD.
- **Works in small numbers:** new entries in tables that have room left.
  With all DLC installed that is, for example, 4 items (`items_3d`), 16
  unlockables, 3 sound banks, 7 Mixtape tracks, 63 characters and 8 cloth
  physics files (`.sim_pc`). There is room for about 320 KB of new texts.
- **Needs the Limit Adjuster:** cars, weapons, inventory items and effects
  added to the game's own tables (the DLC overwrites them), new explosions,
  spawn ranks and animation groups, and vehicles that crush cars.

If your mods don't all fit, the loader goes through them in load order,
loads every mod that still fits and writes `LEFT OUT` with the reason for
the others. It also warns when the mods need more than a game table holds.
Those mods are still loaded, and the game may crash or miss items.

## Uninstalling

Delete `PackfileLoader.asi`, `PackfileLoader.log`, the `mods_cache` folder
and, if you like, the `mods` folder. No game file was ever changed.

## Troubleshooting

Everything goes to `PackfileLoader.log` in the game folder:

| Log says | Meaning |
|---|---|
| `UNSUPPORTED GAME EXE` | DX9 mode or another game build. Start the game in DX10/DX11 mode. |
| `SRTT LIMIT ADJUSTER NOT FOUND` | Not an error. Mods load within the game's own limits (see "Without the Limit Adjuster"). |
| `LEFT OUT <mod>: ...` | The game has no room for this mod. Install the Limit Adjuster, or remove other mods. |
| `WARNING: ... needed, the game has room for ...` | Your mods need more than the game can hold. Install the Limit Adjuster. |
| `SKIPPED <mod>: ...` | The mod wasn't loaded. The reason follows (bad file, name clash with a game packfile, ...). |
| `CONFLICT: ...` | Two mods changed the same thing. The named mod's version is used. To change that, see [Load order](#load-order). |
| `nothing has changed since the merge of ...` | Not an error. The last merge is used again, and its report follows. |
| `NOTE: <file>.str2_pc ...` | The loader can't tell what this new package is, so the game won't find it. For the mod's author: see MODDING.md. |
| `WARNING: a loose ... is in the game folder` | A loose file in the game folder or in `update\` hides a mod's copy. |
| `... can't be merged ..., using <mod>'s copy` | That file isn't mergeable. The first mod's copy is used whole. |

No log at all means the ASI loader didn't load the `.asi`. Check that
`dinput8.dll` is the Ultimate ASI Loader and sits next to the exe.

## Making mods

See [MODDING.md](MODDING.md) for how to build packfiles, write partial
tables, delete entries, merge sound banks and add text, and for questions and
answers about packfiles and the loader. The `examples`
folder has small ready-made mods with their sources. `tools\vpp_tool.py`
(Python 3) lists, extracts and builds `.vpp_pc` packfiles.
[Gibbed's tools](https://www.saintsrowmods.com/forum/threads/gibbed-tools.639/)
work too.

## Known limitations

- Only the DX10/DX11 exe is supported (see Requirements).
- The game saves at most 20 garage cars that are DLC or added cars. With
  more than that, cars can be lost or duplicated after loading. The Limit
  Adjuster keeps all of them.
- About 350 of the game's `.xtbl` files aren't entry tables. If several
  mods ship one of those, the first mod's copy is used whole (logged).
- Deleting with `remove` works in `.xtbl` tables only, not in `.asm_pc`,
  sound banks, texture packs, strings or `.str2_pc` contents.
- When two mods change the same lines of a Lua file inside a `.str2_pc`,
  the higher-priority mod's lines win (logged as `CONFLICT`); binary files
  inside (`.vint_doc`, meshes) can't be merged at all.
- The game can't load more string tables, its 14 slots are all used. Texts
  of mods are merged into the game's own tables instead (MODDING.md).
- Up to 512 mod packfiles. Mod packfile names can be up to 60 characters
  and can't match a game packfile's name.

## Building from source

Needs Visual Studio 2022 (or its Build Tools) with the C++ x86 tools.
Making the release zip also needs Python 3.

```
build.bat                -> build\PackfileLoader.asi
build.bat selftest       -> also the offline checks (usage in tests\selftest.cpp and tests\*.py)
python make_release.py   -> builds, then dist\SRTT-PackfileLoader_v<version>\ and its .zip
```

How it works is described in the header comments of `src\*.cpp` / `src\*.h`.

## License

MIT, see [LICENSE](LICENSE). Includes
[safetyhook](https://github.com/cursey/safetyhook) (Boost Software License
1.0) and [Zydis/Zycore](https://github.com/zyantific/zydis) (MIT); see
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

Made by MadeOfPuddin with Claude. Ideas, direction and in-game testing by MadeOfPuddin.
