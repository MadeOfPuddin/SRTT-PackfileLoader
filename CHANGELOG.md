# Changelog

## 1.0.2 (2026-12-28)

- Counts how much memory the biggest character and the biggest character
  close-up need. The SRTT Limit Adjuster 1.0.2 then makes enough room, so mods
  can give characters bigger textures. Without it, the log warns about
  characters that don't fit.
- Fixes a hang while the game starts when another mod replaces both patch
  packfiles with different menu sizes, for example the packfile version of the
  Super Ethical Patch, together with a mod that changes a menu.
- Mods that change `dlc1_character_definitions.xtbl` are merged into the version
  from the game's last patch, not into the older one of the DLC.

## 1.0.1 (2026-12-26)

- A vehicle marked with `<Chassis_Can_Crush>` keeps crushing cars when another
  mod with a higher priority also changes that vehicle's `_veh.xtbl`.
- Fixes a crash when an older mod has put its own `.asm_pc` file right into the
  game folder, for example `vint_doc_containers.asm_pc`. The game then read
  the sizes in that file for menus that mods in `mods\` change, and crashed
  when such a menu opened. The loose file is now merged too, with the highest
  priority, and the game reads the merged copy. The file itself isn't changed.
- The same goes for menus (`.str2_pc`) that lie loose in the game folder with
  sizes that don't fit them, which could freeze the game while it starts.
- Menus and other packages (`.str2_pc`) that lie loose in the game folder are
  merged with those of the mods in `mods\`, with the highest priority. Before,
  the loose file hid the changes of all mods to the same package.
- The log warns about every file of a mod that a loose file in the game folder
  overrides, not only about those in `update\`.

## 1.0.0 (2026-12-25)

First public release.

- Mounts every `*.vpp_pc` in `<game>\mods\` with priority over the base
  game, the official patches and the DLC. Load order is alphabetical, or as
  the player lists the mods in `mods\load_order.txt`, and
  broken mods are skipped and logged instead of stopping the boot.
- `.xtbl` tables merged entry by entry against the game's copy: partial
  tables, list items matched by their identifying field, several mods
  combined, conflicts logged with their exact path.
- `remove` markers delete entries, fields and list items.
- `all` rules change or remove every matching list item or entry at once.
  Matches are chosen by the fields inside a `remove all`, or by
  `where="field=value;..."` with `*` / `?` wildcards and `|` alternatives.
  `where=` without `all` changes or removes only the first match.
- `.asm_pc` merged by container. Container sizes are recomputed for every
  `.str2_pc` a mod ships, in every game `.asm_pc` that lists it.
- New `.str2_pc` files need no `.asm_pc` when the loader can tell what they are
  (items, characters, vehicles, clothing, UI images, ...): it makes the entry.
- Container entries can be written as XML (`.asm.xml`, or loose
  `mods\asm\*.xml`), the format of Gibbed's ConvertASM. Sizes, files and flags may be left
  out.
- `.str2_pc` packages shipped by several mods merged file by file against
  the game's copy: Lua/text line by line (a copy built on another mod's is
  merged against that one), `.xtbl` / pegs / banks by their own rules, new
  files added; repacked like the game's.
  Lines several mods only add at the same spot are all kept (no conflict);
  a copy that changes lines another mod added is still merged against it.
  Partial `.str2_pc` copies (only the changed / added inner files) work
  for a single mod too: the rest comes from the game's copy.
- Wwise `.bnk_pc` banks merged by HIRC object, including switch container
  tables. Partial banks are allowed. Banks inside `soundboot.vpp_pc` can
  be replaced too.
- Banks with audio (`*_media.bnk_pc`) merged sound by sound. A mod may ship only
  the sounds it adds or changes, and the `.mbnk_pc` is made to fit.
- Texture packs (`.cpeg_pc` + `.gpeg_pc`) merged by texture: partial pegs
  allowed, so several mods can add or change textures in the same peg
  (for example the menu sheets in `interface-backend`).
- Strings files (`*.strings.txt`, loose `mods\strings\*.txt`) merged into
  the game's string tables for every language. `_en`, `_de`, ... at the end of
  the name makes a file for one language.
- String tables (`.le_strings`) merged text by text: partial tables, several
  mods with the same table, and tables with a name of their own. New texts
  are shown in English in languages a mod has no text for.
- Same-named files from different subfolders of one mod are all merged.
- The merged files are kept in `mods_cache` and used again when nothing changed.
  After a change only what it affects is merged again.
- Loose mod folders: `mods\<name>\` loads like `mods\<name>.vpp_pc`. It is
  repacked automatically, and only when its files change.
- The game exe is checked before anything is patched: only the Steam / GOG
  `SaintsRowTheThird_DX11.exe` is supported, and anything else is left
  alone (logged).
- `tools\vpp_tool.py`: list, extract and pack `.vpp_pc` files, including
  whole folders. It reads every game packfile, including the condensed
  `soundboot.vpp_pc`.
- Vehicle components (`externalized_components.cvcomp_pc` + `.gvcomp_pc`,
  the wheel / rim / tire models every car's components use) merged record
  by record against the game's copy: a mod may ship only the records it
  adds or changes, and several mods adding records (e.g. two wheel packs)
  all load.
- Tables the game streams from a `.str2_pc` package instead of the loose
  copy (`vehicle_cust_cameras_new.xtbl`, cutscene `*-lightset.xtbl`, mission
  `*_tod_override.xtbl`, activity tables, `running_man_globals.xtbl`) now
  get the mods' changes: the merged table is written into the game's str2
  as well, and its asm container sizes are synced.
- Loose mod files are written into every game `.str2_pc` package that holds
  a file of the same name (e.g. a weapon model replacer reaches the copies of
  the gun inside cutscene packages). A peg inside a package is merged texture
  by texture; asm container sizes are synced.
- Sound banks: a switch container whose tables can be read two ways in the
  game's copy (e.g. the weapon fire-tail switch) is now merged using the
  layout every mod's copy agrees on, instead of reporting a conflict and
  dropping one mod's changes.
- Items named in a mod's cutscene table are copied into the cutscene's
  package.
- Mods can bring their own UI image sheets (`ui_bms_*`).
- Animations (`.anim_pc`) in mods are preloaded, and cloth physics files
  (`.sim_pc`) are registered.
- Works together with the SRTT Limit Adjuster: the loader counts what the
  installed mods need, and the Limit Adjuster raises its limits to fit.
- Also works without the Limit Adjuster, for replacing, merging and small
  additions. Only the number of packfiles is raised then. Mods the game has
  no room for are left out, and the log says which and why.
- Works with the GOG version too (same exe build).
