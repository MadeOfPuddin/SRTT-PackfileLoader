#pragma once
#include "needs.h"      // EffectiveReadFn, NeedStepFn, NameLists

// what the mods add, by name: "items" (clothing, hair), "outfits", "vehicles", "weapons", "rims"; and "dlc weapons": the game's own.
// now = the copies the game will load, game = its own; modFiles: lower-case names of the mods' files
NameLists ModAddedNames(EffectiveReadFn now, EffectiveReadFn game, NeedStepFn step, const std::vector<std::string>& modFiles, Report* log);
