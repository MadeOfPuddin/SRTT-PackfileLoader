# Examples

Small, safe mods that show how the loader merges tables. To try one, copy
its `.vpp_pc` into `<game>\mods\` with the game closed. To undo it, delete
the file again. Each mod's `.xtbl` source sits in the folder of the same
name, with comments explaining it.

| Packfile | Shows | What changes in-game |
|---|---|---|
| `example_01_cheap_friendly_fire` | Changing one value | Friendly Fire costs $1,000 to buy instead of $5,000 |
| `example_02a_planet_saints_masks` + `example_02b_planet_saints_boots` | Two mods adding to the same list | Planet Saints also sells the Heavyweight Mask and Murderbrawl Mask (02a) and the Rebel Kid Boots (02b) |
| `example_03a_rim_jobs_cheap` + `example_03b_rim_jobs_expensive` | Two mods conflicting | Rim Jobs costs $2,500 (03a wins). The log reports the conflict |
| `example_04_planet_saints_no_cowboy_hat` | Removing a list item | Planet Saints no longer sells the Wild West Hat |

After installing, `PackfileLoader.log` shows what each mod contributed.

To rebuild the packfiles after editing a source (Python 3):

```
python build_examples.py
```

The rules behind all this are in [MODDING.md](../MODDING.md).
