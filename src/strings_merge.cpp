// strings_merge.cpp -- see strings_merge.h.
#include "strings_merge.h"
#include <algorithm>
#include <cstring>

uint32_t StringKeyHash(const std::string& key)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t h = 0;
    for (unsigned char ch : key)
    {
        if (ch >= 'A' && ch <= 'Z') ch = ch - 'A' + 'a';
        h = table[(h ^ ch) & 0xFF] ^ (h >> 8);
    }
    return h;
}

static uint32_t U32(const std::string& d, size_t o) { uint32_t v; memcpy(&v, d.data() + o, 4); return v; }
static void Put32(std::string& d, uint32_t v) { d.append((const char*)&v, 4); }

bool ParseLeStrings(const std::string& d, LeStrings& out, std::string& err)
{
    out = LeStrings();
    if (d.size() < 12 || U32(d, 0) != 0xA84C7F73u || (uint8_t)d[4] != 1 || d[5] != 0)
        return err = "not an SR3 .le_strings file", false;
    unsigned nb = (uint8_t)d[6] | (uint8_t)d[7] << 8;
    uint32_t count = U32(d, 8);
    if (!nb || (nb & (nb - 1)) || 12 + 8ull * nb > d.size())
        return err = "bad bucket count", false;
    std::vector<uint32_t> offs;
    for (unsigned b = 0; b < nb; b++)
    {
        uint32_t c = U32(d, 12 + 8 * b), o = U32(d, 16 + 8 * b);
        if (!c) continue;
        if (o + 4ull * c > d.size() || offs.size() + c > d.size() / 4) return err = "bucket out of range", false;
        for (uint32_t i = 0; i < c; i++) offs.push_back(U32(d, o + 4 * i));
    }
    std::sort(offs.begin(), offs.end());
    offs.erase(std::unique(offs.begin(), offs.end()), offs.end());
    size_t end = 0; // of the string before
    for (uint32_t e : offs)
    {
        if (e < end || e + 6ull > d.size()) return err = "entry out of range", false;
        std::u16string t;
        size_t j = e + 4;
        for (;; j += 2)
        {
            if (j + 2 > d.size()) return err = "unterminated string", false;
            char16_t ch = (char16_t)((uint8_t)d[j] | (uint8_t)d[j + 1] << 8);
            if (!ch) break;
            t.push_back(ch);
        }
        end = j + 2;
        out.entries.push_back({U32(d, e), std::move(t)});
    }
    if (out.entries.size() != count) return err = "string count doesn't match the header", false;
    out.buckets = nb;
    return true;
}

std::string BuildLeStrings(const LeStrings& t)
{
    unsigned nb = t.buckets;
    std::vector<std::vector<uint32_t>> buckets(nb);
    uint32_t pos = 12 + 8 * nb + 4 * (uint32_t)t.entries.size();
    std::string blobs;
    for (auto& e : t.entries)
    {
        auto& bl = buckets[e.first & (nb - 1)];
        bl.insert(bl.begin(), pos + (uint32_t)blobs.size()); // newest first, as the game's compiler
        Put32(blobs, e.first);
        for (char16_t ch : e.second) { blobs.push_back((char)(ch & 0xFF)); blobs.push_back((char)(ch >> 8)); }
        blobs.append(2, '\0');
    }
    std::string out;
    Put32(out, 0xA84C7F73u);
    out.push_back(1); out.push_back(0);
    out.push_back((char)(nb & 0xFF)); out.push_back((char)(nb >> 8));
    Put32(out, (uint32_t)t.entries.size());
    uint32_t p = 12 + 8 * nb;
    std::string arrays;
    for (auto& bl : buckets)
    {
        Put32(out, (uint32_t)bl.size());
        Put32(out, bl.empty() ? 0xFFFFFFFFu : p);
        for (uint32_t o : bl) Put32(arrays, o);
        p += 4 * (uint32_t)bl.size();
    }
    return out + arrays + blobs;
}

// UTF-8 -> UTF-16; false on malformed input.
static bool Utf8ToUtf16(const std::string& s, std::u16string& out)
{
    out.clear();
    for (size_t i = 0; i < s.size();)
    {
        unsigned char c = s[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 3; }
        else return false;
        if (i + 1 + n > s.size()) return false;
        for (int k = 1; k <= n; k++)
        {
            unsigned char cc = s[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = cp << 6 | (cc & 0x3F);
        }
        i += 1 + n;
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            out.push_back((char16_t)(0xD800 + (cp >> 10)));
            out.push_back((char16_t)(0xDC00 + (cp & 0x3FF)));
        }
        else
            out.push_back((char16_t)cp);
    }
    return true;
}

std::string Utf16ToUtf8(const std::u16string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); i++)
    {
        uint32_t cp = s[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000)
            cp = 0x10000 + ((cp - 0xD800) << 10) + (s[++i] - 0xDC00);
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) { out.push_back((char)(0xC0 | cp >> 6)); out.push_back((char)(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) { out.push_back((char)(0xE0 | cp >> 12)); out.push_back((char)(0x80 | (cp >> 6 & 0x3F))); out.push_back((char)(0x80 | (cp & 0x3F))); }
        else { out.push_back((char)(0xF0 | cp >> 18)); out.push_back((char)(0x80 | (cp >> 12 & 0x3F))); out.push_back((char)(0x80 | (cp >> 6 & 0x3F))); out.push_back((char)(0x80 | (cp & 0x3F))); }
    }
    return out;
}

static std::string Trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

void ParseStringsText(const std::string& textIn, const std::string& label, const std::string& fileLang,
                      std::vector<StringDef>& out, std::vector<std::string>& warnings)
{
    std::string text = textIn.compare(0, 3, "\xEF\xBB\xBF") == 0 ? textIn.substr(3) : textIn;
    std::string lang = fileLang;
    size_t pos = 0;
    for (int line = 1; pos <= text.size(); line++)
    {
        size_t nl = text.find('\n', pos);
        std::string raw = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        std::string s = Trim(raw);
        std::string where = label + " line " + std::to_string(line);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        if (s[0] == '[')
        {
            std::string l = s.back() == ']' ? Trim(s.substr(1, s.size() - 2)) : "";
            for (char& c : l) c = (char)tolower((unsigned char)c);
            if (l == "default") lang = fileLang;
            else if (l == "en") lang = "us";
            else if (l.size() == 2 && isalpha((unsigned char)l[0]) && isalpha((unsigned char)l[1])) lang = l;
            else warnings.push_back("    " + where + ": bad section '" + s + "' (want [de], [fr]... or [default]); lines up to the next section skipped"), lang = "?";
            continue;
        }
        if (lang == "?") continue;
        size_t eq = s.find('=');
        std::string key = eq == std::string::npos ? "" : Trim(s.substr(0, eq));
        bool keyOk = !key.empty();
        for (unsigned char c : key) keyOk = keyOk && c > ' ' && c < 0x7F;
        if (!keyOk)
        {
            warnings.push_back("    " + where + ": expected KEY = text, skipped");
            continue;
        }
        std::string v = Trim(s.substr(eq + 1)), un;
        for (size_t i = 0; i < v.size(); i++)
        {
            if (v[i] == '\\' && i + 1 < v.size()) { un.push_back(v[i + 1] == 'n' ? '\n' : v[i + 1]); i++; }
            else un.push_back(v[i]);
        }
        StringDef d;
        if (!Utf8ToUtf16(un, d.text))
        {
            warnings.push_back("    " + where + ": text isn't valid UTF-8 (save the file as UTF-8), skipped");
            continue;
        }
        d.lang = lang;
        d.key = key;
        d.hash = StringKeyHash(key);
        d.source = where;
        out.push_back(std::move(d));
    }
}
