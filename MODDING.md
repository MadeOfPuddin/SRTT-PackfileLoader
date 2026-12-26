# Making mods for the SRTT Packfile Loader

A mod is a packfile (`.vpp_pc`) in `<game>\mods\`. Any file inside it
overrides the game's file of the same name, whichever game packfile that
one lives in (base game, patch or DLC). Some file types are **merged**
instead of replaced, which is what lets mods be small and work together.

Contents:
[Building a packfile](#building-a-packfile) ·
[Priority](#priority) ·
[Tables (.xtbl)](#tables-xtbl) ·
[Deleting with `remove`](#deleting-with-remove) ·
[Many at once with `all`](#changing-or-removing-many-at-once-with-all) ·
[.asm_pc and .str2_pc](#asm_pc-and-str2_pc) ·
[Sound banks](#sound-banks-bnk_pc) ·
[Texture packs](#texture-packs-cpeg_pc--gpeg_pc) ·
[Vehicle components](#vehicle-components-externalized_components) ·
[Text (strings)](#text-strings) ·
[Adding cars, weapons and more](#adding-cars-weapons-effects-animations-and-physics-items) ·
[Other files](#other-files) ·
[Checking your mod](#checking-your-mod) ·
[Questions and answers](#questions-and-answers)

## Building a packfile

**While you work on a mod you don't need to build one.** A folder in
`<game>\mods\` is loaded exactly like a packfile of the same name:
`mods\my_mod\` (subfolders included) works like `mods\my_mod.vpp_pc`, with
the same merging, rules, priority and log. Edit a file, start the game, and
the loader repacks the folder by itself. It caches the result in
`mods_cache\` and repacks only when a file was added, removed or changed, so
large folders cost boot time only after an edit.

- If a folder and a packfile have the same name, the folder is used and the
  log says the packfile was skipped.
- `mods\strings\`, `mods\asm\` and `mods\soundboot\` are not mods (see below).
  Hidden files and names starting with `.` are ignored. Empty folders are
  skipped.
- To share the mod, pack the same folder (below). The result is the same
  file the loader builds.

`tools\vpp_tool.py` (Python 3, no extra packages):

```
python vpp_tool.py list    <pack.vpp_pc>
python vpp_tool.py extract <pack.vpp_pc> <out folder> [file names...]
python vpp_tool.py pack    <out.vpp_pc> <files and/or folders...>
```

- **Get the game's files** to see their structure, for example
  `python vpp_tool.py extract "<game>\packfiles\pc\cache\misc_tables.vpp_pc" out shop_names.xtbl`.
- **Pack a folder:** `python vpp_tool.py pack "<game>\mods\my_mod.vpp_pc" my_mod_src`
  packs everything in `my_mod_src`, subfolders included.
- **Packfiles have no folders inside.** Every file is stored under its bare
  file name, and the game finds files by name only. Subfolders just keep
  your sources tidy.
- **Same name in two subfolders:** both copies are packed, and the loader
  merges them as if they were two mods. The copy packed first (sorted path
  order) wins conflicts. The log calls them `my_mod.vpp_pc #1`, `#2`, ...
- Packfile names: anything ending in `.vpp_pc`, up to 60 characters, but
  not the name of one of the game's own packfiles (such a mod is skipped).
- `pack` writes uncompressed packfiles, which the game reads fine.
  Leave yours uncompressed too.

[Gibbed's tools](https://www.saintsrowmods.com/forum/threads/gibbed-tools.639/)
work as well: `Gibbed.SaintsRow3.PackVPP.exe` builds packfiles and
`Gibbed.SaintsRow3.UnpackVPP.exe` extracts them. Build without extra options:

```
Gibbed.SaintsRow3.PackVPP.exe my_mod.vpp_pc my_mod_src
```

- **Better not use `-c` (compress).** It is fine for a mod with nothing but
  tables, text, scripts and loose texture files. The game can't read
  `.str2_pc` files or sound banks (`.bnk_pc`, `.mbnk_pc`) from a compressed
  packfile, and `.str2_pc` files are normally compressed inside already.
- **Never use `-n` (condense).** The game can't read any file in a condensed
  packfile, so the mod won't work.

The log has a `WARNING` line for mods packed in a way the game can't read.

## Priority

Mods are loaded in alphabetical order of their file names, unless the player
has set another order in `mods\load_order.txt` (see the
[README](README.md#load-order)). "Higher priority" below means earlier in that
order. All mods beat the game's own files. That list belongs to the player:
don't ship one with a mod, it would replace theirs. If your mod has to win over
another one, say so in its description.

`mods\asm` and `mods\strings` always come before all mods. Loose files in the
game folder or in its `update\` folder beat everything, including mods (only
`.asm_pc` and `.str2_pc` files are merged). Avoid shipping files there.

## Tables (.xtbl)

Every `.xtbl` a mod ships is merged onto the game's copy, even when only
one mod has it. So **a mod only lists what it changes or adds**:

```xml
<root>
<Table>
	<Shop_Names>
		<Name>Friendly_Fire</Name>
		<Ownership>
			<Cost>1000</Cost>
		</Ownership>
	</Shop_Names>
</Table>
</root>
```

This changes one price. Every other shop, and every other field of this
shop, keeps the game's value.

**How things are matched:**

- **Entries** (the children of `<Table>`) are matched by their `<Name>`.
  An entry the game doesn't have is added.
- **Fields** inside an entry are matched by tag name.
- **List items** (a tag that repeats, or the only kind of tag inside a
  plural container such as `<Items>` or `<flags>`) are matched by their
  identifying field: `<Name>` if every item has a different one, else the
  first plain field every item has with no value repeated (for example `<Item>`
  in a store's `<Store_Item>`, `<Weapon>` in `store_weapons.xtbl`). Items
  without fields (`<Flag>name</Flag>`) are matched by their text. If no
  field qualifies, items are matched by position. See
  [Lists without a unique name](#lists-without-a-unique-name).
- New items are added. An item with a known identity is updated in place.
- **Nothing is deleted by leaving it out.** Use `remove` for that (next
  section).
- **Full copies work too.** A mod may ship the whole table with its edits.
  Only the differences from the game's copy count, and new entries keep
  their position.
- **Order:** an addition goes right after the element that precedes it in
  your file. In a partial file (nothing known before it), it goes to the
  end of its list.

**Several mods:** all additions and changes are combined. For example, two
mods adding clothes to the same store both get their items in. Only the same
value set differently by two mods is a conflict: the higher-priority mod
wins and the log names the exact place, for example
`CONFLICT: entry 'Rim_Jobs' > Ownership > Cost`.

**Not mergeable:** about 350 game `.xtbl` files aren't entry tables (no
`<Table>`, or entries without `<Name>`). A mod's copy of one of those
replaces the game's whole, and with several mods the first one wins
(logged).

### Lists without a unique name

Many lists have no `<Name>`, for example the weapon loadouts in
`spawn_info_ranks.xtbl`:

```xml
<weapon_loadout>
	<weapon_loadout_elm><chance>70</chance><firearm>Pistol-Police</firearm><thrown>grenade</thrown></weapon_loadout_elm>
	<weapon_loadout_elm><chance>20</chance><firearm>Shotgun-Police</firearm><thrown>grenade</thrown></weapon_loadout_elm>
	<weapon_loadout_elm><chance>7</chance><firearm>Pistol-Police</firearm><thrown>grenade</thrown></weapon_loadout_elm>
	...
</weapon_loadout>
```

The identifying field is the first field that **every item has** and **no
two items share**, checked in the game's list and in every mod's copy of
it. Here `<firearm>` repeats (`Pistol-Police` twice), so the items are
identified by `<chance>`. To give the 70% slot a different gun, name the
rank, the team and the slot:

```xml
<Rank>
	<Name>NG Rank 2</Name>
	<per_team_info>
		<per_team_elm>
			<Team>Police</Team>
			<weapon_loadout>
				<weapon_loadout_elm>
					<chance>70</chance>
					<firearm>Rifle-NG</firearm>
				</weapon_loadout_elm>
			</weapon_loadout>
		</per_team_elm>
	</per_team_info>
</Rank>
```

The slot's `<thrown>grenade</thrown>` stays, and so does everything else.

**Changing the identifying field itself creates a new item.** With the
list above, changing a slot's `<chance>` value adds a slot rather than
editing one. Remove the old slot and add the new one instead:
`<weapon_loadout_elm remove><chance>70</chance></weapon_loadout_elm>`, then
the new slot with all its fields.

**When values repeat.** If two slots both have `<chance>50</chance>`:

- **They differ in another field** (say `Pistol-Police` and
  `Shotgun-Police`): that field identifies them instead. Writing
  `<chance>50</chance><firearm>Rifle-NG</firearm>` would then add a third
  slot. To swap a gun, remove the old slot and add a complete new one:

  ```xml
  <weapon_loadout_elm remove><firearm>Pistol-Police</firearm></weapon_loadout_elm>
  <weapon_loadout_elm>
  	<chance>50</chance>
  	<firearm>Rifle-NG</firearm>
  	<thrown>grenade</thrown>
  </weapon_loadout_elm>
  ```

- **They are identical:** no field qualifies, so slots are matched by
  position among items with the same first value. The first
  `<chance>50</chance>` in your file is the game's first 50% slot, the
  second is the second. To change only the second one, put a placeholder
  for the first in front of it. A placeholder that changes nothing is
  enough:

  ```xml
  <weapon_loadout_elm><chance>50</chance></weapon_loadout_elm>
  <weapon_loadout_elm>
  	<chance>50</chance>
  	<firearm>Rifle-NG</firearm>
  </weapon_loadout_elm>
  ```

Your own copy of the list counts too. If two items in your file share a
value, that field can't identify them either.

Often simpler: target items by their values with `where=` instead (see
[Many at once with `all`](#changing-or-removing-many-at-once-with-all)).
For example, `<weapon_loadout_elm where="firearm=Pistol-Police;chance=7">`
reaches exactly that slot, however the list is matched. When in doubt, check
what the game gets: extract the table from `mods_cache\patch_mods.vpp_pc`
after a launch.

## Deleting with `remove`

To delete something, list it with a bare `remove` attribute and just
enough inside to identify it. `remove="1"`, `"true"` and `"yes"` work too.

```xml
<!-- a whole entry -->
<Shop_Names remove><Name>Friendly_Fire</Name></Shop_Names>

<!-- one list item: give the item's identifying field -->
<Store>
	<Name>Planet_Saints</Name>
	<Items>
		<Store_Item remove><Item>cowboyhat</Item></Store_Item>
	</Items>
</Store>

<!-- one field -->
<Shop_Names>
	<Name>Planet_Saints</Name>
	<Ownership><Discount remove/></Ownership>
</Shop_Names>
```

- One marker removes one element. If the game has several entries with the
  same `<Name>`, use one marker per copy, in order, or use `remove all`
  (next section).
- If one mod removes what another changes, the higher-priority mod decides
  and the log says `CONFLICT`.
- A marker for something the game doesn't have is logged as a note.
- Markers never reach the game. The exception is a table that isn't
  mergeable (see above), which is used as is.
- `remove` works in `.xtbl` files only.

## Changing or removing many at once with `all`

An element with `all` is a **rule** rather than an item. It applies to every
item of its kind in that list that matches it. Put it directly inside
`<Table>` and it applies to whole entries instead.

**Removing:** `remove all` deletes every match. The fields inside it are
what to match, so it reads like a search:

```xml
<!-- notoriety_spawn.xtbl: every Morningstar spawn group using the Brute_M
     vehicle, at every notoriety level -->
<Table>
	<Name>morningstar</Name>
	<group_info>
		<group_info remove all>
			<tag_name>G_MStar_Brute_M</tag_name>
		</group_info>
	</group_info>
</Table>
```

A plain `remove` here would only hit one of them: this list has no unique
field (each vehicle tag appears once per level), so its items are matched by
position.

**Changing:** `all` without `remove` copies the fields inside it into every
match. Everything else in those items stays. Choose which items with
`where=`:

```xml
<!-- every level-5 spawn group of this gang gets chance 0.1 -->
<group_info all where="level=5">
	<chance>0.1</chance>
</group_info>

<!-- every Pistol-Police loadout slot gets a Rifle-NG instead -->
<weapon_loadout_elm all where="firearm=Pistol-Police">
	<firearm>Rifle-NG</firearm>
</weapon_loadout_elm>
```

**`where=`** works with both forms (and alone, see "Only the first match"
below):

- `where="field=value"` matches items whose plain field `<field>` has that
  value. Case doesn't matter.
- `*` matches any text and `?` any single character:
  `where="tag_name=G_*_Brute_*"` catches every gang's Brute vehicles.
- `|` separates alternatives: `where="Name=morningstar|deckers|luchadores"`.
  Wildcards work in each alternative, and `|` works in the fields inside a
  `remove all` too.
- Several conditions, separated by `;`, must all match:
  `where="level=5;tag_name=*Brute*"`.
- No `where=` and nothing inside: every item. `<group_info remove all/>`
  empties the list, so you can then list your own items.

**Whole entries:** a rule directly inside `<Table>` needs no `<Name>`. It
matches entries by `where=` (`Name` works as a field too), and may contain
rules of its own. For example, this is a complete `notoriety_spawn.xtbl`
that takes the Brutes away from the three gangs:

```xml
<root>
<Table>
	<Table all where="Name=morningstar|deckers|luchadores">
		<level_info>
			<level_info all><brute_cap>0</brute_cap></level_info>
		</level_info>
		<group_info>
			<group_info remove all where="tag_name=*_Brute_*"/>
		</group_info>
		<group_details>
			<group_details remove all where="tag_name=*_Brute_*"/>
		</group_details>
	</Table>
</Table>
</root>
```

More examples:

```xml
<Rank all where="type=National Guard">
	<Hit_Points>2000</Hit_Points>
</Rank>

<Table all where="Name=luchadores">
	<group_details>
		<group_details remove all where="npc_name=npc_Brute*"/>
	</group_details>
</Table>
```

**Only the first match:** leave out `all` and a `where=` rule hits just
the first matching item, in list order:

```xml
<!-- the first Pistol-Police slot becomes a Rifle-NG, later ones stay -->
<weapon_loadout_elm where="firearm=Pistol-Police">
	<firearm>Rifle-NG</firearm>
</weapon_loadout_elm>

<!-- remove the first Pistol-Police slot -->
<weapon_loadout_elm remove where="firearm=Pistol-Police"/>
```

This also works on whole entries (`<Rank where="type=National Guard">`
changes the first National Guard rank). The filter always looks at the
game's values, so two first-match rules with the same filter hit the same
item. To reach a later one, make the filter more specific, for example
`where="firearm=Pistol-Police;chance=7"`.

**How rules combine:**

- An item your mod also lists explicitly is left to that listing. The rule
  skips it, and the log says so.
- Among your own rules, `remove` beats changing, and a later rule's field
  beats an earlier one's.
- The filter looks at the game's version of each item. For an item the
  game doesn't have, it looks at the first mod that adds it.
- A rule acts like your mod changing or removing each match itself. So if
  another mod changes the same item, the higher-priority mod decides and the
  log says `CONFLICT`, exactly as with hand-written edits.
- The log lists every rule with its number of matches. A rule that matches
  nothing is reported as a note, which usually means a typo in a field name
  or value. A rule inside another rule runs once for each match of the
  outer rule, and the log sums it up in one line ("matched 18 in 3 of 25
  places").

## .asm_pc and .str2_pc

`.str2_pc` files are small packfiles of their own (a vehicle's or UI
screen's models, textures, ...). The game reads them through size numbers
stored in `.asm_pc` files, so a changed `.str2_pc` with stale numbers makes
the game read garbage. The loader takes care of that:

- **Ship only the `.str2_pc`.** For every `.str2_pc` a mod ships, the
  container of the same name has its sizes recomputed in every game
  `.asm_pc` that lists it, the official patch's copies included. A mod
  changing a `.str2_pc` doesn't need an `.asm_pc`.
- **`.asm_pc` files a mod ships are merged by container name.** Containers
  identical to the game's don't count, changed ones replace the game's,
  new ones are added. A mod may ship an `.asm_pc` with only its own
  containers. Two mods changing one container differently: the
  higher-priority mod wins (`CONFLICT`).
- A loose `.asm_pc` in the game folder or in `update\` is merged like a mod's,
  with the highest priority. The game then reads the merged copy instead of
  the loose file. The same goes for a loose `.str2_pc` that a mod has too.
  Other loose files still override all packfiles.

### Partial .str2_pc

A mod's `.str2_pc` may hold only the inner files it changes or adds (for
example `hud.str2_pc` with just `hud.lua`). If it lacks any file the game's
copy has, it is merged against the game's copy like a multi-mod
`.str2_pc`: the missing files come from the game, yours replace or are
added, and the container sizes are recomputed. Don't ship an `.asm_pc`
container listing only your files for it; the loader's size sync needs
no `.asm_pc` at all.

### Several mods shipping the same .str2_pc

When two or more mods ship the same `.str2_pc` (for example two mods
editing the weapon store's `store_weapon.lua`), the loader unpacks every
copy and the game's own, merges them file by file and packs the result
the way the game does. A `.str2_pc` only one mod ships is used as it is,
unless it is a **partial** copy (see above).

- Each file inside is compared with the game's copy. A file a mod left
  unchanged doesn't count, so ship the whole `.str2_pc` as usual: only
  your real changes take part.
- A file changed by one mod is taken from that mod.
- A file changed differently by several mods is merged by type:
  - `.lua` / `.txt`: line by line against the game's file. Edits in
    different places are all kept. Where two mods changed the same lines
    differently, the higher-priority mod's lines are used and the log says
    `CONFLICT ... lines a-b`. Check those spots: the other mod's remaining
    edits may rely on the lines it lost.
  - Lines that several mods only *add* at the same spot (no game line
    deleted or changed there, for example new functions appended at the
    end of the file) are all kept, the higher-priority mod's first. The log
    says `lines added by A and B both kept`.
  - If your file is built on top of another mod's (it is closer to that
    mod's file than to the game's), it is merged against that mod's file,
    so adding to or changing lines the other mod added is not a conflict.
    The log says `... is built on ...`.
  - `.xtbl`, peg pairs (`.cpeg_pc` + `.gpeg_pc`) and `.bnk_pc`: merged as
    described in their sections.
  - Anything else (`.vint_doc` layouts, meshes, ...): the higher-priority
    mod's copy (`CONFLICT`).
- Files the game's `.str2_pc` doesn't have are added. Nothing is removed
  because a mod's copy lacks a file.
- The container sizes in the `.asm_pc` files are recomputed from the
  merged `.str2_pc`. If mods ship `.asm_pc` files for it, size-only
  differences are ignored and new files (primitives) from every mod are
  kept, in the same order as in the merged `.str2_pc`.
- Merging a large `.str2_pc` takes a moment. The result is kept in `mods_cache\`
  and used again until the game's copy or any mod's copy changes.

### New .str2_pc files: no .asm_pc needed

The game finds a `.str2_pc` only through a container entry in an `.asm_pc`.
For a new `.str2_pc` that no `.asm_pc` or `.asm.xml` lists, the loader makes
the entry itself when it is certain what the package is:

| Package | How it is recognised |
|---|---|
| Item | its name is an `<Item>` in `items_3d.xtbl`; the kind comes from `<streaming_category>` and `<LargeProp>` |
| Character | its name is in `character.xtbl` |
| Vehicle | `<car>_<n>` with `<car>_<n>.ccar_pc`; `<car>.xtbl` has a `<Variant>` with that `<File_Id>` |
| Clothing | `custmesh_<number>` or `custmesh_<number>f` |
| Close-up | `<name>_high` with `<name>_high.cpeg_pc` and `.matlib_pc` (weapon), or of a character |
| UI image | textures only, and named `ui_...` or `l_...`, or listed in `ui_images.xtbl` |
| UI document | holds a `.vint_doc` |
| Effect | `<name>.cefct_pc` and its textures |
| Decal | one `vfx_decal....matlib_pc` |

The log says `made N missing container(s) of type ...`. When the loader isn't
certain, it makes nothing and the log has a `NOTE` with the reason. Then use
an `.asm.xml`.

### .asm.xml: container entries as text

Put `<name>.asm.xml` in your mod for entries of `<name>.asm_pc`, for example
`ui_images.asm.xml`. To add or correct an entry without a mod, for example a
missing one of a mod somebody else made, put a plain `ui_images.xml` in
`<game>\mods\asm\`. Files there come before all mods.

```xml
<?xml version="1.0"?>
<AsmFile>
  <Containers>
    <ContainerEntry>
      <Name>my_texture</Name>
      <Type>UI peg</Type>
    </ContainerEntry>
  </Containers>
</AsmFile>
```

- This is the XML of Gibbed's `ConvertASM -x`. Its files work unchanged:
  rename `customize_item.xml` to `customize_item.asm.xml`.
- Everything the loader can work out may be left out: the files, their order,
  sizes and flags come from your `.str2_pc`. For a container the game already
  has, what you leave out stays as in the game.
- `<Type>` and `<Allocator>` may be names or numbers.
- If you write `<Primitives>`, list all files of the container.
- Types that work with a name and a type only: Character, Character High Res,
  Player, Cust Component, Cust Shaderball, Cust Composite (one texture),
  Zscene, Decal, Effects Preload, Weapon High Res, Vehicle, Vehicle Fully
  Customizable, UI, UI peg, Vehicle customization camera, Small static mesh,
  Large static mesh, Environmental item, Items Preload, Items Preload Mempool,
  activity_type, Skybox. Cutscenes, missions and city zones need the full
  entry.
- An entry with a mistake is left out, and the log says which line and why.
- If a mod has the same container in an `.asm_pc` and an `.asm.xml`, the
  `.asm_pc` wins.

### Which form to use

| Ship | When |
|---|---|
| only the `.str2_pc` | the default, for everything in the first table |
| a short `.asm.xml` (name and type) | the log has a `NOTE` for your package, or you want to set one value |
| a full `.asm.xml` | missions, cutscenes, city zones |
| a full `.asm_pc` | the mod must also work without this loader |

An `.asm_pc` can hold only your own containers, but can't leave out sizes or
other fields. The sizes are recomputed in all cases, except for a container
that lists files its `.str2_pc` doesn't have: there yours are kept.

## Sound banks (.bnk_pc)

SR3's Wwise banks (version 53) are merged by HIRC object id onto the
game's copy:

- **A mod may ship a partial bank**: just the `BKHD` chunk plus a `HIRC`
  chunk with the objects it adds or changes. Objects left out are kept.
- Changed objects are taken from the mod and new ones are added.
- Two mods changing one **switch container** (type 6) differently: its
  child list, each switch value's children and the child parameters are
  merged item by item, so several mods can each add their own entries (for
  example one engine sound per car to the shared vehicle banks). Any other
  object changed differently by two mods: the higher-priority mod wins
  (`CONFLICT`).
- **Banks with the audio itself** (`*_media.bnk_pc`) are merged sound by sound,
  by the sound's id. Here too a mod may ship a bank with only the sounds it adds
  or changes. The matching `*_media.mbnk_pc` is made by the loader, so you
  don't have to ship it. Two mods changing one sound differently: the
  higher-priority mod wins (`CONFLICT`).
- Other banks the game doesn't have are used whole. With several mods, the
  first one wins.
- **Banks in `soundboot.vpp_pc`** (for example `vehicles_cache.bnk_pc`) are
  loaded into memory at boot and normally can't be modded. The loader
  replaces them too, so ship them in your packfile like any other bank.
  Their size may change.
- Loose `<game>\mods\soundboot\<bank>.bnk_pc` files also replace soundboot
  banks, but only if they keep the original's exact size. Prefer the
  packfile.

## Texture packs (.cpeg_pc + .gpeg_pc)

A peg is a pair of files: `<name>.cpeg_pc` (texture list) and
`<name>.gpeg_pc` (pixel data). Pegs the game has loose in a packfile (for
example `interface-backend` in `misc.vpp_pc`) are merged by texture name
onto the game's copy:

- **A mod may ship a partial peg** holding just the textures it adds or
  changes. Textures left out are kept, so two mods can each add their own
  textures to the same peg.
- Changed textures are taken from the mod (their size and format may
  change), new ones are added. Two mods changing one texture differently:
  the higher-priority mod wins (`CONFLICT`).
- Always ship **both** files. A mod with only one half is left out of the
  merge (logged).
- Pegs inside a `.str2_pc` are merged too, when a mod ships the peg as a
  loose file (see [Other files](#other-files)) or several mods ship that
  `.str2_pc` (see above). Pegs with multi-frame textures and pegs the game
  doesn't have are used whole.
- `interface-backend` and `ui_bms_dlc_al` live in a fixed-size game memory
  pool with little room to spare. The Limit Adjuster enlarges it by whatever
  mods add to those two pegs. Without it, about 320 KB can be added.

### Your own HUD / menu images (bitmap sheets)

A mod can bring its own bitmap sheet without touching `interface-backend`,
the same way the game loads the DLC sheet `ui_bms_dlc_al`:

- `ui_bms_<yours>.cpeg_pc` + `ui_bms_<yours>.gpeg_pc`: a peg the game doesn't
  have, whose name starts with `ui_bms_`, holding the sheet texture
  `ui_bms_<yours>.tga` (uncompressed or DXT, like the game's sheets).
- `ui_bms_<yours>.xtbl`: the sheet's image rectangles (`<BitmapSheets>` with
  `<Images><Properties>` name / StartX / StartY / ImageWidth / ImageHeight).
- `bitmap_sheets.xtbl` with a row `<BitmapSheets><Name>ui_bms_<yours></Name>`.

The loader loads every such peg into the interface pool right after
`ui_bms_dlc_al.peg` (logged as `mod interface peg` and
`mod interface pegs (CALL ...)`), and the Limit Adjuster makes the pool
bigger by its size. Without the Limit Adjuster, all mods together can add
about 320 KB. Image names are looked up in all loaded sheets, so they must
be unique.

## Vehicle components (externalized_components)

`vehicles_preload`'s `externalized_components.cvcomp_pc` + `.gvcomp_pc`
hold the wheel, rim and tire models every car's `W_*` / `R_*` components
resolve to. Mods shipping this pair are merged **by record** (matched by
name) against the game's copy, even when only one mod ships it:

- A record left identical to the game's doesn't count; records a mod leaves
  out are kept, so a mod may ship the game's file plus its records, or only
  its records. Nothing is removed by omission.
- New records are added with the mod's own lookup key; a changed game record
  keeps its slot and takes the mod's geometry and materials.
- Two mods changing or adding one record differently: the higher-priority
  mod wins, logged as `CONFLICT`.
- Ship both halves of the pair in the same packfile. Textures go in
  `externalized_components.cpeg_pc` / `.gpeg_pc`, merged like any peg.
- The game loads this model into small fixed memory pools; the log's
  `content needs: vehicle components cpu/gpu` lines show what the installed
  mods need (CPU pool 65,536 bytes, GPU 9,445,376 bytes unless raised).

## Text (strings)

Texts are merged one by one into the game's own string tables, from all mods.
There are two ways to ship them, and a mod can use both:

- **Strings files**: plain text. The easier way, and the keys stay readable.
- **String tables** (`.le_strings`): the game's own format, for mods that
  already have them.

### Strings files

A plain text file named `<anything>.strings.txt` in your packfile, or loose in
`<game>\mods\strings\<anything>.txt`:

```
# comment (; works too)
MY_CAR_NAME = Blue Racer
MY_HELP_TEXT = First line\nSecond line

[de]
MY_CAR_NAME = Blauer Renner

[default]
MY_OTHER_KEY = back to all languages
```

- `KEY = text` sets the text for every language. A `[de]`, `[fr]`, ...
  section overrides it for that language only (`en de es fr it nl pl ru
  cz`). `[default]` switches back.
- The file is UTF-8 (BOM optional). Escapes: `\n` new line, `\\`
  backslash.
- A key the game already has is replaced where the game keeps it. A new
  key is added to the `static` table.
- Square brackets are the game's formatting codes, in strings files and tables
  alike: `[format][color:red]text[/format]`, `[image:ui_text_star]`. The game
  shows any other word in them as `unrecognized`, so use `( )` in normal text.

**One file per language:** end the name in `_` and the language, for example
`my_mod_en.strings.txt` and `my_mod_de.strings.txt` (loose:
`mods\strings\my_mod_de.txt`). Every line is then for that language, no section
needed. Sections still work, and `[default]` switches back to the file's
language. The languages are the same as above. A name that doesn't end like that
is for every language.

### String tables (.le_strings)

- **A copy of a game table**, for example `static_us.le_strings`, is compared
  with the game's. Only texts that are changed or new count, and texts it leaves
  out are kept. So a table with just your own texts is enough.
- **A table with its own name**, for example `my_mod_us.le_strings`, works too.
  The name must end in `_` and one of the game's language codes (`us de es fr it
  nl pl ru cz`). Texts the game has are replaced where the game keeps them, new
  ones go into `static`.
- Several mods can ship the same table. All their changes are used.
- A damaged table is left out, with a `WARNING` in the log.
- Tables must be loose in your packfile. The game has none inside a `.str2_pc`
  and wouldn't load one from there, so the loader doesn't look there either.
- The game never loads its own `voice_script`, `platform_ps3` and
  `platform_xbox360` tables. Copies of them are ignored.

### How much text fits

The game has a fixed amount of memory for the texts of one language. About
320 KB of it are free in German, the longest one, and more in the others. A
character takes 2 bytes, and each new text 10 more. The DLC tables (`dlc1`,
`dlc2`, `dlc3`) have their own memory, with less than 2 KB free in German.

When mods need more, the Limit Adjuster makes the memory bigger, so there is
nothing to do. Without it the log has a `WARNING`, and whole tables are missing:
the game then shows their keys instead of the texts.

### Missing languages

A new text that a language doesn't get from any mod is shown in English there
(`_en` or `[en]` in strings files, `_us` in tables), so nobody sees raw keys. This
is only for texts the game doesn't have: changing an English text of the game
leaves its translations alone. If there is no English text either, the other
languages show the key. For tables the log has a `NOTE` about that.

### Which text wins

For each text and language, from first to last:

1. loose files in `mods\strings\`, alphabetically
2. `.strings.txt` files of all mods, in priority order
3. `.le_strings` tables of all mods, in priority order
4. the game

So a strings file beats every table, even one of a mod with higher priority. In
one packfile, the file that comes first wins. A text for one language beats one
for every language among strings files.

If two mods set a text differently, the log has a `CONFLICT` line. Tables hold no
keys, only their ids, so it may name a text like `id 1A2B3C4D`. Two keys with the
same id are logged as `HASH COLLISION`.

## Adding cars, weapons, effects, animations and physics items

Partial tables let a mod append new entries to the base game's tables. For
some kinds of content the game needs help to keep them, which is the Limit
Adjuster's part (always on, there is nothing to set). Tell your players to
install it if your mod adds cars, weapons, effects, animation groups,
crushing vehicles, or more than a few cloth physics files.
What works without it is described after this list:

- **Cars** added to `vehicles.xtbl` (no `<Framework>` field, after the 104
  vanilla `<Vehicle>` entries) would take the DLC cars' slots. They
  load after the DLC cars instead (from slot 121). Garage unlocks in
  `unlockables.xtbl` are read once the cars exist, and `cheats.xtbl`,
  `spawn_info_groups.xtbl` and `notoriety_spawn.xtbl` may name added and DLC
  cars (those tables are read before the cars exist; they are filled
  in afterwards). The Limit Adjuster has room for 256 vehicles in all
  (vanilla 132).
- **Weapons** added to `weapons.xtbl` / `items_inventory.xtbl` would be
  overwritten by the DLC weapons. They go to weapon slot 92+ and inventory
  slot 104+ instead. The Limit Adjuster has room for 250 inventory items in
  all (vanilla 110).
- **Cloth physics** (`.sim_pc`, hair and clothing that swings): the game
  only knows the ones in its own packfiles. The loader registers
  every `.sim_pc` in a mod at boot (first mod wins for a name; the game's
  own can't be replaced). The item's wear option must name it:
  `<Cloth_Sim_Filename><Filename>cm_my_hair.simx</Filename></Cloth_Sim_Filename>`.
  The game alone holds 384 physics files and uses 376, so without the Limit
  Adjuster only 8 new ones fit. The rest is skipped and logged.
- **Effects** added to `effects.xtbl` (not to a `dlcN_effects.xtbl`) would
  be overwritten by the DLC effects. They go after the DLC's instead. New
  `vfx.xtbl` entries need nothing special.
- **Animations** (`.anim_pc`): the game preloads only its own. The
  loader preloads every `.anim_pc` in a mod too, if `anim_files.xtbl` has
  an entry for it with `<Preload>True</Preload>`. The first mod wins for a
  name, and an animation the game preloads itself can't be replaced this way.
- **Animation groups** added by a mod reload like the built-in group they
  descend from. A weapon whose group is `G` uses the group `DualG`, if there
  is one, for its dual-wield reload.
- **Cutscene items**: a mod's `<cutscene>.cte_xtbl` may name items the
  cutscene doesn't contain. The loader copies each item's files, and its
  default magazine, into the cutscene's package.
- **Crushing vehicles**: `<Chassis_Can_Crush>Yes</Chassis_Can_Crush>` in a
  mod's `_veh.xtbl` makes that vehicle crush cars like a tank, without the
  tank's armour.

Don't put `<Is_DLC>True</Is_DLC>` on the garage unlock of an added car: the
game then grants the car again on every load.

### Small additions without the Limit Adjuster

The game's tables have a little room left. With all DLC installed and no
other mods, these can be added:

| Table | Free | Table | Free |
|---|---|---|---|
| Characters | 63 | Cheats | 103 |
| Items (`items_3d`) | 4 | Unlockables | 16 |
| Homies (`homies`) | 4 | AI personalities | 3 |
| Sound banks | 3 | Radio cues | 10 |
| Mixtape tracks | 7 | VFX (`vfx.xtbl`) | 11 |
| Store camera views | 4 | UI images | 516 |
| Animation sounds | 31 | Cloth physics (`.sim_pc`) | 8 |

- All mods share this room. If they need more, the log warns
  (`WARNING: items_3d: 440 needed, the game has room for 430`), and items
  can be missing or the game can crash.
- Explosions, spawn ranks and animation groups have no room at all.
- Cars, weapons, inventory items and effects added to `vehicles.xtbl`,
  `weapons.xtbl`, `items_inventory.xtbl` and `effects.xtbl` are overwritten
  by the DLC. The log warns about that too.

`PackfileLoader.log` shows how many physics files (`mod sims`) and
animations (`mod anims`) were loaded, and names each one that wasn't.
`LimitAdjuster.log` shows which slot each added car / weapon got.
`[Diag] SimLookups=1` in `LimitAdjuster.ini` also logs items whose physics
file isn't registered.

## Other files

Everything else (models, textures, loose scripts, ...) replaces the game's
file whole. If several mods ship the same file, the
highest-priority mod's copy is used and the log says so.

**Files that also sit inside `.str2_pc` packages:** many models, textures
and tables have copies in the game's `.str2_pc` packages, for example a gun
inside cutscene packages. Ship the file loose in your packfile, and the
loader also writes it into every game package that holds a file of that
name. Tables are written in their merged form and pegs are merged texture by
texture. The container sizes are updated for you.

## Checking your mod

Start the game and read `PackfileLoader.log`. It lists every mod found, every
merged file with each mod's changed/added/removed counts, and every conflict,
note and warning. If nothing changed since the last start, the log says so and
repeats the report of the last merge. The merged files themselves are in
`mods_cache\patch_mods.vpp_pc` (extract them with `vpp_tool.py` to see exactly
what the game gets).

The `examples` folder has small mods with their sources: changing a value,
two mods adding to one list, a conflict, and a removal.

## Questions and answers

### Which kinds of packfile work?

A packfile can be compressed, condensed, both, or neither:

| Packfile | Gibbed's option | How it is stored | Example from the game | As a mod |
|---|---|---|---|---|
| Plain | none | files as they are | `patch_uncompressed` | works, use this one |
| Compressed | `-c` | each file compressed by itself | `patch_compressed` | works for some files, see below |
| Condensed | `-n` | files back to back, without gaps | `preload_anim`, `preload_rigs` | doesn't work, the loader skips it |
| Both | `-c -n` | all files in one compressed block | `soundboot` | doesn't work, the loader skips it |

### Why can the game use condensed packfiles when mods can't?

It loads its own condensed packfiles into memory whole. It can't read single
files from one, and that is how it reads a mod's packfile.

### Why does the game use compressed and condensed packfiles at all?

Any packfile can be loaded into memory. The kinds differ in how quickly that
goes from a disc or a slow hard drive:

- Condensed: all files arrive in one read. Useful only when all of them are
  wanted at once. (Knobby, a Volition programmer, on
  [saintsrowmods.com](https://www.saintsrowmods.com/forum/threads/packfile-format-for-sr4.3004/).)
- Plain: files start at multiples of 2048 bytes, so a single file can be read or
  streamed without the rest. The size goes back to CD drives
  ([Knobby again](https://www.saintsrowmods.com/forum/threads/asm-and-vpp-file-formats.8448/)).
- Compressed: less to read and less space on the disc. (An assumption: Volition
  doesn't seem to have written about this one.)

For a mod on a PC the difference is too small to matter.

### What works in a compressed packfile?

| Files | Works |
|---|---|
| Tables, texts, scripts, textures, rigs, `.asm_pc` | yes, the game reads them whole |
| `.anim_pc`, `.sim_pc` | yes, the loader reads them |
| `.str2_pc` and sound banks the loader merges | yes, the merged copy isn't compressed |
| Other `.str2_pc`, for example of a new car or item | no |
| Other sound banks, `_media` banks too | no, apart from very small ones and those in `soundboot` |

The game reads the last two kinds in pieces, which it can't do in a compressed
packfile. The log has a `WARNING` line that names the files.

### Can I use `.le_strings` tables from an existing mod?

Yes, as they are. A whole table and one with only a few texts both work, and
several mods can ship the same one. See [Text (strings)](#text-strings).

### How do I make a translation of the game or a mod?

Ship a strings file for the language, for example `my_mod_de.strings.txt`, or a
table such as `static_de.le_strings`. Texts you leave out stay as they are.

### What is the `mods_cache` folder?

The game reads packfiles, so the loader writes what it makes to disk:

- `patch_mods.vpp_pc`: every file that had to be merged (tables, texts, `.asm_pc`,
  packages, sound banks, textures).
- `patch_mods.cache`: what was merged, to see at the next start what changed.
- `<folder>.vpp_pc`: a packed copy of each loose mod folder.

If nothing changed since the last start, all of it is used again. If something
did, only what it affects is merged again. You can delete the folder while the
game is closed. The next start makes it again and takes longer.

### Is everything in my mod copied to `mods_cache`?

No. Only merged files and loose mod folders are. Everything else is read
straight from the mod's own packfile.

### When are a mod's files loaded?

| Files | Loaded by | When |
|---|---|---|
| Animations (`.anim_pc`), cloth physics (`.sim_pc`) | the loader | at startup, into memory |
| Sound banks that are in the game's `soundboot` | the loader | at startup, into memory |
| Tables, texts | the game | mostly at startup |
| Cars, weapons, clothes, streamed audio | the game | when it needs them |

### Why does the loader load animations and physics files itself?

The game only loads the ones in its own packfiles. They have to be in memory to
be used, so caching them would not save anything.

### Do two mods with the same sound file overwrite each other?

No, both kinds of sound bank are merged:

- Events and settings (`.bnk_pc`) are merged object by object.
- The audio itself (`_media.bnk_pc`) is merged sound by sound, by the sound's id.
  New sounds of every mod are added, changed ones replaced, and sounds that a mod
  leaves out are kept. So a mod can ship a bank with only the sounds it adds or
  changes.

If two mods change the same sound differently, the mod with the higher priority
wins, and the log has a `CONFLICT` line.

The matching `_media.mbnk_pc` is the list of sounds at the start of the bank. You
don't have to ship it: the loader makes it to fit the bank.

A bank with audio is only written to `mods_cache` if it has to be merged: several
mods ship it, or a mod's copy lacks sounds of the game. The log then says
`merged ... from ...`, otherwise `... taken whole from <mod>`.

The game has two limits here, and the SRTT Limit Adjuster raises both:

- Audio must start within the first 128 MB of a bank, with the Limit Adjuster
  within 2 GB. The game's own `radio_misc_media` is already at about 120 MB. Sounds
  that don't fit are left out, with a `WARNING` in the log.
- Weapon banks have room for 24 sounds and vehicle banks for 15, with the Limit
  Adjuster for up to 127.
