#pragma once
// Entry-level merging of .xtbl tables that more than one mod ships.
//
// An .xtbl is <root><Table><Entry>...</Entry>...</Table>...</root>, where
// each entry of the Table is identified by its <Name> child (plus how many
// earlier entries share that Name, since a few vanilla tables repeat
// names). Merging is a 3-way merge against the game's own copy:
//   - an entry a mod left identical to the game's copy doesn't count as a
//     change, so a mod shipping a full copy of the table only contributes
//     the entries it actually edited or added;
//   - edited entries replace the game's version in place; new entries are
//     appended;
//   - if two mods change or add the same entry differently, the merge
//     descends into it: record fields are matched by tag, and list-like
//     children (a tag that repeats, or the only tag inside a container such
//     as <Items><Store_Item>.. / <flags><Flag>..) are matched by identity
//     and unioned -- so e.g. two mods adding clothes to the same store, or
//     weapons to store_weapons.xtbl, both keep their additions. Identity is
//     the list's key field: a plain-value child every element has, with no
//     repeated values (<Name> preferred; <Item> for Store_Item, <Weapon>
//     for store_weapons' <Entry>), else first child element, else text.
//     Only the same plain value set differently by two mods is a real
//     conflict: the higher-priority mod (earlier in the list) wins and the
//     exact path is reported;
//   - every changed element is OVERLAID onto the game's version, even when
//     only one mod touches it: nothing a mod leaves out is ever deleted
//     (entries, fields or list items), so a mod may ship a partial table
//     with only its new/changed entries, and a changed entry may list only
//     its new list items -- removing takes an explicit marker (next point);
//   - to DELETE something, a mod ships a marker in its place: the same
//     element with a bare `remove` (or remove="1"/"true"/"yes") on its
//     start tag and just enough inside to identify it --
//       whole entry:   <Entry remove><Name>Rifle-Killshot</Name></Entry>
//       record field:  <Cost remove/>                   (inside the entry)
//       list item:     <Store_Item remove><Item>foo</Item></Store_Item>
//                      <Flag remove>NO_SELL</Flag>
//     A list-item marker must carry the list's key field (see above). One
//     marker removes one occurrence (entries sharing a Name: one marker
//     each, in order). Removal vs. another mod's change of the same element:
//     the higher-priority mod decides, reported as CONFLICT; a marker for
//     something the game doesn't have is reported as a note. Markers never
//     reach the game -- unless the table can't be merged at all (fallback
//     to the top mod's copy, logged), where the marker stays in as-is;
//   - an element with `all` is a RULE for every sibling of its tag (every
//     list item, or every table entry when it sits directly in <Table>)
//     that matches its filter: where="field=value;field=value" (all must
//     match; * and ? wildcards, a|b alternatives; case-insensitive; field =
//     a plain child of the item) plus, for `remove all`, the plain fields
//     inside it. Rules inside a rule run per match of the outer one and are
//     reported once, summed up. where= WITHOUT `all` is the same rule for
//     the FIRST match only (list / table order): <x where="...">fields</x>
//     changes it, <x remove where="..."/> removes it;
//       <group_info remove all><tag_name>G_MStar_Brute_M</tag_name></group_info>
//       <group_info remove all where="tag_name=G_*_Brute_*"/>
//       <group_info all where="level=5"><chance>0.1</chance></group_info>
//       <Rank all where="type=National Guard"><Hit_Points>2000</Hit_Points></Rank>
//     `remove all` deletes the matches (no filter = the whole list); `all`
//     overlays its fields onto them (no where = every item). A rule fills
//     only its own mod's column with a made-up version per match, which
//     then merges like any change (priorities, CONFLICTs). Items the mod
//     lists itself are left to that listing; among one mod's rules,
//     `remove` beats setting and a later rule's field beats an earlier one.
//     The filter looks at the game's item (else the first mod version).
//     Each rule's match count is reported; rules are never output;
//   - new elements are placed right after the element preceding them in the
//     mod's own file, so a full copy keeps its exact order; a partial file's
//     additions (no known predecessor) go at the end of their list.
// Everything outside the Table (templates, categories) comes from the
// game's copy, or from the highest-priority mod's copy if the game has none.

#include <string>
#include <vector>

struct XtblSource
{
    std::string label; // for messages, e.g. mod packfile name
    const std::string* text;
};

// base may be null (file doesn't exist in the base game). mods are in
// priority order, highest first. Returns false with err set if any input
// can't be merged (no <Table>, an entry without <Name>, malformed XML);
// the caller should then fall back to using the highest-priority copy.
bool MergeXtbl(const std::string* base, const std::vector<XtblSource>& mods,
               std::string& out, std::vector<std::string>& report, std::string& err);
