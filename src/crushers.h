#pragma once
#include "needs.h"      // EffectiveReadFn
#include <string>
#include <vector>

// names of the vehicles whose <car>_veh.xtbl says Chassis_Can_Crush Yes / True, each followed by \n. Only tables that a mod
// has are read, as merged: another mod may change the same car with a table that holds only what it changes
std::string ModCrushers(EffectiveReadFn read, const std::vector<std::string>& modFiles);
