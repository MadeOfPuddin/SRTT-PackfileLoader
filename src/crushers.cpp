// crushers.cpp -- the vehicles that mods mark with <Chassis_Can_Crush> in their _veh.xtbl, by name, for
// LimitAdjuster's content_crush.cpp.

#include "crushers.h"
#include <set>

static std::string LowerOf(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static std::string Field(const std::string& x, const char* tag)
{
    std::string open = std::string("<") + tag + ">";
    size_t a = x.find(open);
    if (a == std::string::npos) return "";
    a += open.size();
    size_t b = x.find('<', a);
    if (b == std::string::npos) return "";
    std::string v = x.substr(a, b - a);
    size_t s = v.find_first_not_of(" \t\r\n"), e = v.find_last_not_of(" \t\r\n");
    return s == std::string::npos ? "" : v.substr(s, e - s + 1);
}

std::string ModCrushers(EffectiveReadFn modCopy, const std::vector<std::string>& modFiles)
{
    std::set<std::string> names;
    for (const std::string& file : modFiles)
    {
        std::string x, n = LowerOf(file);
        if (n.size() <= 9 || n.compare(n.size() - 9, 9, "_veh.xtbl") != 0 || !modCopy(n, x)) continue;
        std::string v = LowerOf(Field(x, "Chassis_Can_Crush"));
        if (v != "yes" && v != "true") continue;
        std::string name = LowerOf(Field(x, "Name"));
        names.insert(name.empty() ? n.substr(0, n.size() - 9) : name);
    }
    std::string out;
    for (auto& n : names) out += n + "\n";
    return out;
}
