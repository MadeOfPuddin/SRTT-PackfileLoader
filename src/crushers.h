#pragma once
#include "needs.h"      // EffectiveReadFn
#include <string>
#include <vector>

// names of the vehicles whose <car>_veh.xtbl in a mod says Chassis_Can_Crush Yes / True, each followed by \n
std::string ModCrushers(EffectiveReadFn modCopy, const std::vector<std::string>& modFiles);
