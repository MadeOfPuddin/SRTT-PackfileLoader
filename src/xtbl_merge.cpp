#include "xtbl_merge.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace
{
struct Node
{
    size_t start = 0, end = 0;           // whole element: '<' .. after final '>'
    size_t innerStart = 0, innerEnd = 0; // content between the tags
    std::string name;
};

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Minimal, tolerant XML element scanner: enough to find element boundaries,
// skipping comments, CDATA, processing instructions and declarations.
// Keeps the original text untouched -- merged output is spliced from it.
class Scanner
{
public:
    explicit Scanner(const std::string& s) : s_(s) {}
    std::string err;

    // Parses the element whose start tag begins at pos ('<').
    bool Element(size_t pos, Node& n, std::vector<Node>* children)
    {
        n = Node();
        n.start = pos;
        size_t p = pos + 1;
        while (p < s_.size() && !IsSpace(s_[p]) && s_[p] != '>' && s_[p] != '/')
            n.name += s_[p++];
        if (n.name.empty()) return Fail("empty tag name", pos);

        size_t gt = TagEnd(p);
        if (gt == std::string::npos) return Fail("unterminated start tag <" + n.name + ">", pos);
        if (s_[gt - 1] == '/')
        {
            n.innerStart = n.innerEnd = n.end = gt + 1;
            return true;
        }
        n.innerStart = p = gt + 1;
        for (;;)
        {
            p = s_.find('<', p);
            if (p == std::string::npos) return Fail("missing </" + n.name + ">", n.start);
            size_t before = p;
            if (!SkipSpecial(p)) return Fail("unterminated comment/CDATA/declaration", before);
            if (p != before) continue;
            if (s_.compare(p, 2, "</") == 0)
            {
                size_t e = s_.find('>', p);
                if (e == std::string::npos) return Fail("unterminated end tag", p);
                std::string closing = s_.substr(p + 2, e - p - 2);
                while (!closing.empty() && IsSpace(closing.back())) closing.pop_back();
                if (closing != n.name) return Fail("<" + n.name + "> closed by </" + closing + ">", p);
                n.innerEnd = p;
                n.end = e + 1;
                return true;
            }
            Node child;
            if (!Element(p, child, nullptr)) return false;
            if (children) children->push_back(child);
            p = child.end;
        }
    }

    // Finds the document's root element.
    bool Root(Node& root, std::vector<Node>& children)
    {
        size_t p = 0;
        if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) p = 3;
        for (;;)
        {
            p = s_.find('<', p);
            if (p == std::string::npos) return Fail("no root element", 0);
            size_t before = p;
            if (!SkipSpecial(p)) return Fail("unterminated prolog", before);
            if (p != before) continue;
            return Element(p, root, &children);
        }
    }

private:
    const std::string& s_;

    bool Fail(const std::string& what, size_t at)
    {
        err = what + " at byte " + std::to_string(at);
        return false;
    }

    // Position of the '>' ending a tag, honoring quoted attribute values.
    size_t TagEnd(size_t p) const
    {
        char quote = 0;
        for (; p < s_.size(); p++)
        {
            char c = s_[p];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '>') return p;
        }
        return std::string::npos;
    }

    // If p (at a '<') starts a comment, CDATA section, processing
    // instruction or <!declaration>, advances p past it. Leaves p alone for
    // ordinary tags. Returns false only if the construct is unterminated.
    bool SkipSpecial(size_t& p) const
    {
        static const char* const kinds[][2] = {{"<!--", "-->"}, {"<![CDATA[", "]]>"}, {"<?", "?>"}, {"<!", ">"}};
        for (const auto& k : kinds)
        {
            if (s_.compare(p, strlen(k[0]), k[0]) != 0) continue;
            size_t e = s_.find(k[1], p + strlen(k[0]));
            if (e == std::string::npos) return false;
            p = e + strlen(k[1]);
            return true;
        }
        return true;
    }
};

// Collapses whitespace that sits purely between tags, so reindenting an
// element doesn't count as a change.
std::string Normalize(const std::string& raw)
{
    std::string r;
    r.reserve(raw.size());
    for (size_t i = 0; i < raw.size();)
    {
        if (!IsSpace(raw[i])) { r += raw[i++]; continue; }
        size_t j = i;
        while (j < raw.size() && IsSpace(raw[j])) j++;
        char prev = r.empty() ? '>' : r.back();
        char next = j < raw.size() ? raw[j] : '<';
        if (!(prev == '>' && next == '<'))
            r.append(raw, i, j - i);
        i = j;
    }
    return r;
}

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) a++;
    while (b > a && IsSpace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

// An element with its original text and its child elements.
struct XNode
{
    std::string tag;
    std::string startTag; // original start tag, e.g. "<Store>" (whole element if self-closing)
    std::string raw;
    std::string norm;
    std::string text;     // trimmed content, for elements without child elements
    std::vector<XNode> kids;
    bool remove = false;    // `remove` marker: delete this element (see xtbl_merge.h)
    bool all = false;       // `all` rule: applies to every matching sibling of this tag (see xtbl_merge.h)
    std::string where;      // the rule's where="field=value;..." filter
    bool first = false;     // where= without `all`: a rule for the FIRST match only
    bool NotItem() const { return all || first; }
    const XNode* origin = nullptr; // a rule copied into the matches of an outer rule: the rule as written
    bool hasMarker = false; // this element or one inside it is a remove marker or an all rule
};

// The marker attributes of a start tag: `remove` and `all` (bare, or
// ="1" / "true" / "yes", any quotes or case) and where="...". The game's
// tables use no attribute but source=, so these can't clash with real data.
void ParseMarkerAttrs(const std::string& startTag, XNode& out)
{
    size_t p = 1;
    while (p < startTag.size() && !IsSpace(startTag[p]) && startTag[p] != '>' && startTag[p] != '/') p++;
    while (p < startTag.size())
    {
        while (p < startTag.size() && (IsSpace(startTag[p]) || startTag[p] == '/' || startTag[p] == '>')) p++;
        size_t a = p;
        while (p < startTag.size() && !IsSpace(startTag[p]) && startTag[p] != '=' && startTag[p] != '>' && startTag[p] != '/') p++;
        std::string attr = startTag.substr(a, p - a);
        while (p < startTag.size() && IsSpace(startTag[p])) p++;
        std::string value;
        bool bare = !(p < startTag.size() && startTag[p] == '=');
        if (!bare)
        {
            p++;
            while (p < startTag.size() && IsSpace(startTag[p])) p++;
            if (p < startTag.size() && (startTag[p] == '"' || startTag[p] == '\''))
            {
                size_t e = startTag.find(startTag[p], p + 1);
                if (e == std::string::npos) e = startTag.size();
                value = startTag.substr(p + 1, e - p - 1);
                p = e + 1;
            }
            else
                while (p < startTag.size() && !IsSpace(startTag[p]) && startTag[p] != '>' && startTag[p] != '/') value += startTag[p++];
        }
        if (attr.empty()) break;
        for (char& c : attr) c = (char)tolower((unsigned char)c);
        if (attr == "where") { out.where = value; out.first = true; continue; }
        for (char& c : value) c = (char)tolower((unsigned char)c);
        bool on = bare || value == "1" || value == "true" || value == "yes";
        if (attr == "remove") out.remove = on;
        else if (attr == "all") out.all = on;
    }
}

bool BuildTree(Scanner& sc, const std::string& doc, size_t start, XNode& out, std::string& err)
{
    Node n;
    std::vector<Node> kids;
    if (!sc.Element(start, n, &kids)) { err = sc.err; return false; }
    out.tag = n.name;
    out.raw = doc.substr(n.start, n.end - n.start);
    out.norm = Normalize(out.raw);
    out.startTag = doc.substr(n.start, (n.innerStart > n.start && n.innerStart <= n.end ? n.innerStart : n.end) - n.start);
    ParseMarkerAttrs(out.startTag, out);
    if (out.all) out.first = false;
    out.hasMarker = out.remove || out.all || out.first;
    if (kids.empty())
        out.text = Trim(doc.substr(n.innerStart, n.innerEnd - n.innerStart));
    for (const Node& k : kids)
    {
        out.kids.emplace_back();
        if (!BuildTree(sc, doc, k.start, out.kids.back(), err)) return false;
        out.hasMarker = out.hasMarker || out.kids.back().hasMarker;
    }
    return true;
}

struct Entry
{
    std::string key;  // Name + occurrence (empty for an `all` rule)
    std::string name; // for messages
    XNode node;
};

// Parses a document's <Table> into entries.
bool ParseTable(const std::string& doc, Node& table, std::vector<Entry>& entries, std::string& err)
{
    Scanner sc(doc);
    Node root;
    std::vector<Node> rootChildren;
    if (!sc.Root(root, rootChildren)) { err = sc.err; return false; }
    const Node* t = nullptr;
    for (const Node& c : rootChildren)
        if (c.name == "Table") { t = &c; break; }
    if (!t) { err = "no <Table> (not a mergeable table)"; return false; }

    std::vector<Node> rows;
    if (!sc.Element(t->start, table, &rows)) { err = sc.err; return false; }

    std::unordered_map<std::string, int> seen;
    for (const Node& row : rows)
    {
        Entry e;
        if (!BuildTree(sc, doc, row.start, e.node, err)) return false;
        if (e.node.NotItem()) // a rule for many entries needs no <Name>
        {
            entries.push_back(std::move(e));
            continue;
        }
        const XNode* nameNode = nullptr;
        for (const XNode& f : e.node.kids)
            if (f.tag == "Name") { nameNode = &f; break; }
        if (!nameNode) { err = "an entry <" + row.name + "> has no <Name>"; return false; }
        e.name = nameNode->text;
        int occurrence = seen[e.name]++;
        e.key = e.name + '\x01' + std::to_string(occurrence);
        entries.push_back(std::move(e));
    }
    return true;
}

// ---- recursive 3-way merge ------------------------------------------------
//
// Called for one element (an entry, or a field inside one) with the game's
// version (may be null) and each mod's version (null = that mod doesn't have
// it, i.e. no opinion). If at most one distinct change exists it's taken
// whole. Only when mods change the same element *differently* does the
// merge descend into its children:
//   - a child tag is treated as a LIST when it repeats under the parent in
//     any version, or when the parent holds nothing but that tag and either
//     the children have children of their own or the parent's name is plural
//     (<Items><Store_Item>..</Store_Item></Items>, <flags><Flag>..).
//     List elements are matched by identity -- their <Name>, else their first
//     child element, else their text -- so different mods' additions all
//     survive (e.g. two mods adding clothes to the same store).
//   - other child tags are RECORD fields, matched by tag name.
//   - nothing is deleted by omission: an element a mod leaves out keeps the
//     game's version (or the other mods' additions). Only an explicit
//     remove="1" marker deletes (handled first, see xtbl_merge.h).
//   - two mods setting the same plain value differently is a real conflict:
//     the higher-priority mod wins and it's reported.

struct MergeCtx
{
    const std::vector<XtblSource>* mods;
    std::vector<std::string>* report;
    std::deque<XNode> made;                    // versions produced by `all` rules
    std::unordered_set<const XNode*> fromRule; // ... and their addresses
    // Rules inside an outer rule run once per match of it (say, in every
    // table entry); they're reported once, summed up, at the end.
    struct Summary { size_t mod; const XNode* rule; std::string what; int hits = 0, own = 0, places = 0, placesHit = 0; };
    std::vector<Summary> summaries;
};

const XNode* ChildByTag(const XNode& n, const std::string& tag)
{
    for (const XNode& k : n.kids)
        if (k.tag == tag) return &k;
    return nullptr;
}

// ---- `all` rules ------------------------------------------------------------
//
// An element with `all` isn't an element of its own: it applies to every
// sibling of its tag (every list item, or every table entry) that matches
// its filter. The filter is where="field=value;field=value" (values may use
// * and ?, case-insensitive; the field is a plain child of the item) plus,
// for `remove all`, the plain fields inside it. `remove all` deletes the
// matches; `all` alone overlays its fields onto them. Each rule only fills
// its own mod's column: for every match the mod doesn't list itself, it
// gets a made-up version (a remove marker, or a partial copy holding the
// rule's fields), which then goes through the normal 3-way merge -- so
// other mods' changes, priorities and CONFLICT reports work as usual.

bool Glob(const char* p, const char* s)
{
    const char *star = nullptr, *retry = nullptr;
    while (*s)
    {
        if (*p == '*') { star = p++; retry = s; }
        else if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s)) { p++; s++; }
        else if (star) { p = star + 1; s = ++retry; }
        else return false;
    }
    while (*p == '*') p++;
    return !*p;
}

typedef std::vector<std::pair<std::string, std::string>> Filter; // field, pattern

Filter FilterOf(const XNode& rule)
{
    Filter f;
    size_t p = 0;
    while (p <= rule.where.size())
    {
        size_t e = rule.where.find(';', p);
        if (e == std::string::npos) e = rule.where.size();
        std::string cond = rule.where.substr(p, e - p);
        size_t eq = cond.find('=');
        if (eq != std::string::npos) f.push_back({Trim(cond.substr(0, eq)), Trim(cond.substr(eq + 1))});
        p = e + 1;
    }
    if (rule.remove)
        for (const XNode& k : rule.kids)
            if (k.kids.empty() && !k.hasMarker) f.push_back({k.tag, k.text});
    return f;
}

std::string FilterText(const Filter& f)
{
    std::string s;
    for (auto& c : f) s += (s.empty() ? "" : "; ") + c.first + "=" + c.second;
    return s.empty() ? "every one" : s;
}

// A pattern may list alternatives: "morningstar|deckers|G_*_Brute_*"
// (no game value contains a |).
bool MatchesAny(const std::string& patterns, const std::string& value)
{
    size_t p = 0;
    for (;;)
    {
        size_t e = patterns.find('|', p);
        if (Glob(Trim(patterns.substr(p, e == std::string::npos ? std::string::npos : e - p)).c_str(), value.c_str())) return true;
        if (e == std::string::npos) return false;
        p = e + 1;
    }
}

bool Matches(const XNode& item, const Filter& f)
{
    for (auto& c : f)
    {
        const XNode* field = ChildByTag(item, c.first);
        if (!field || !field->kids.empty() || !MatchesAny(c.second, field->text)) return false;
    }
    return true;
}

const XNode* Make(MergeCtx& ctx, XNode n)
{
    n.startTag = "<" + n.tag + ">";
    if (n.remove) n.raw = n.norm = "\x03remove";
    else
    {
        n.raw = n.startTag;
        for (const XNode& k : n.kids) n.raw += k.raw;
        n.raw += "</" + n.tag + ">";
        n.norm = Normalize(n.raw);
    }
    ctx.made.push_back(std::move(n));
    ctx.fromRule.insert(&ctx.made.back());
    return &ctx.made.back();
}

// Marks the rules inside a copied element as copies of the originals.
void Inherit(XNode& copy, const XNode& orig)
{
    if (copy.NotItem()) copy.origin = orig.origin ? orig.origin : &orig;
    for (size_t i = 0; i < copy.kids.size() && i < orig.kids.size(); i++) Inherit(copy.kids[i], orig.kids[i]);
}

// One place a rule may hit: an entry or a list item, with every mod's version.
struct Target { const XNode* base; std::vector<const XNode*>* vers; std::string tag; };

// Applies mod `m`'s rules (in file order) to the targets.
void ApplyRules(size_t m, const std::vector<const XNode*>& rules, std::vector<Target>& targets,
                const std::string& path, MergeCtx& ctx)
{
    for (const XNode* rule : rules)
    {
        Filter f = FilterOf(*rule);
        int hits = 0, own = 0;
        for (Target& t : targets)
        {
            if (t.tag != rule->tag) continue;
            const XNode*& mine = (*t.vers)[m];
            const XNode* item = t.base; // what the filter looks at
            for (size_t i = 0; !item && i < t.vers->size(); i++)
            {
                const XNode* v = (*t.vers)[i];
                if (v && !v->remove && !ctx.fromRule.count(v)) item = v;
            }
            if (!item || !Matches(*item, f)) continue;
            if (mine && !ctx.fromRule.count(mine)) // the mod lists this one itself: that wins
            {
                own++;
                if (rule->first) break;
                continue;
            }
            hits++;
            if (mine && mine->remove) // already removed by an earlier rule
            {
                if (rule->first) break;
                continue;
            }
            XNode made;
            made.tag = rule->tag;
            if (rule->remove) made.remove = true;
            else
            {
                if (mine) made.kids = mine->kids; // an earlier rule's fields; later rules win
                for (const XNode& k : rule->kids)
                {
                    XNode copy = k;
                    Inherit(copy, k);
                    auto same = std::find_if(made.kids.begin(), made.kids.end(), [&](const XNode& x) { return x.tag == k.tag; });
                    if (same != made.kids.end()) *same = std::move(copy);
                    else made.kids.push_back(std::move(copy));
                }
            }
            mine = Make(ctx, std::move(made));
            if (rule->first) break;
        }
        std::string what = std::string(rule->remove ? "remove " : "") + (rule->first ? "first <" : "all <") + rule->tag + "> (" + FilterText(f) + ")";
        if (rule->origin)
        {
            auto s = std::find_if(ctx.summaries.begin(), ctx.summaries.end(),
                                  [&](const MergeCtx::Summary& x) { return x.mod == m && x.rule == rule->origin; });
            if (s == ctx.summaries.end())
            {
                ctx.summaries.push_back({m, rule->origin, what});
                s = ctx.summaries.end() - 1;
            }
            s->hits += hits;
            s->own += own;
            s->places++;
            if (hits) s->placesHit++;
            continue;
        }
        std::string ownText = own ? " (+" + std::to_string(own) + " the mod lists itself, left to that)" : "";
        if (hits) ctx.report->push_back("    " + path + ": " + what + " from " + (*ctx.mods)[m].label + " matched " + std::to_string(hits) + ownText);
        else ctx.report->push_back("    note: " + path + ": " + what + " from " + (*ctx.mods)[m].label + " matched nothing" + ownText);
    }
}

// Identity of a list element: the value of the list's key field if it has
// one (see KeyField), else its <Name>, else its first child element, else
// its own text.
std::string Identity(const XNode& n, const std::string& keyField)
{
    if (!keyField.empty())
        if (const XNode* k = ChildByTag(n, keyField)) return k->text;
    if (const XNode* k = ChildByTag(n, "Name")) return k->text;
    if (!n.kids.empty()) return Trim(n.kids[0].text.empty() ? n.kids[0].norm : n.kids[0].text);
    return n.text;
}

// Picks the field that identifies elements of list `tag`: a plain-value
// child every such element has (in every version) with no value repeated
// within a version -- <Name> if that qualifies, else the first qualifying
// field in document order. E.g. <Item> for Store_Item, <Weapon> for
// store_weapons' <Entry> (whose first child is sometimes <Mission>, so
// "first child" alone would be unreliable). Empty if nothing qualifies.
std::string KeyField(const std::string& tag, const std::vector<const XNode*>& parents)
{
    std::vector<std::string> candidates;
    for (const XNode* p : parents)
        for (const XNode& e : p->kids)
            if (e.tag == tag && !e.NotItem())
                for (const XNode& f : e.kids)
                    if (f.kids.empty() && std::find(candidates.begin(), candidates.end(), f.tag) == candidates.end())
                        candidates.push_back(f.tag);
    auto it = std::find(candidates.begin(), candidates.end(), std::string("Name"));
    if (it != candidates.end()) std::rotate(candidates.begin(), it, it + 1);

    for (const std::string& field : candidates)
    {
        bool ok = true;
        for (const XNode* p : parents)
        {
            std::vector<std::string> values;
            for (const XNode& e : p->kids)
            {
                if (e.tag != tag || e.NotItem()) continue;
                const XNode* f = ChildByTag(e, field);
                if (!f || f->text.empty() || std::find(values.begin(), values.end(), f->text) != values.end()) { ok = false; break; }
                values.push_back(f->text);
            }
            if (!ok) break;
        }
        if (ok) return field;
    }
    return std::string();
}

bool IsListTag(const std::string& tag, const std::vector<const XNode*>& parents)
{
    bool homogeneous = true, nested = false;
    std::string parentTag;
    for (const XNode* p : parents)
    {
        parentTag = p->tag;
        int count = 0;
        for (const XNode& k : p->kids)
        {
            if (k.NotItem()) continue; // rules aren't items
            if (k.tag != tag) { homogeneous = false; continue; }
            count++;
            if (!k.kids.empty()) nested = true;
        }
        if (count > 1) return true;
    }
    bool plural = !parentTag.empty() && (parentTag.back() == 's' || parentTag.back() == 'S');
    return homogeneous && (nested || plural);
}

std::string Tabs(int n) { return std::string(n, '\t'); }

// Adds a key the merge hasn't seen yet. It goes right after `anchor` -- the
// element preceding it in the mod's own file -- so a mod shipping a full
// copy with additions placed mid-list keeps its exact order. Without an
// anchor (first element of its list, or the anchor isn't known) it's
// appended; that's where a partial file's additions end up.
void InsertKey(std::vector<std::string>& order, const std::string& key, const std::string* anchor)
{
    if (anchor)
    {
        auto it = std::find(order.begin(), order.end(), *anchor);
        if (it != order.end()) { order.insert(it + 1, key); return; }
    }
    order.push_back(key);
}

std::string MergeNode(const XNode* base, const std::vector<const XNode*>& vers, const std::string& path, int depth, MergeCtx& ctx)
{
    std::vector<size_t> changers;
    for (size_t i = 0; i < vers.size(); i++)
        if (vers[i] && (!base || vers[i]->norm != base->norm))
            changers.push_back(i);
    if (changers.empty())
        return base ? base->raw : std::string();

    // Remove markers. The highest-priority mod with an opinion decides
    // between removing and changing; the losing side is reported. Two mods
    // removing the same element agree.
    std::string removers, keepers;
    for (size_t c : changers)
        (vers[c]->remove ? removers : keepers) += ((vers[c]->remove ? removers : keepers).empty() ? "" : " and ") + (*ctx.mods)[c].label;
    if (!removers.empty())
    {
        if (vers[changers[0]]->remove)
        {
            if (!keepers.empty())
                ctx.report->push_back("    CONFLICT: " + path + " is removed by " + removers + " but changed by " + keepers + " -- removed");
            else if (!base)
                ctx.report->push_back("    note: " + path + " is marked remove by " + removers + ", but the game has no such element");
            return std::string();
        }
        ctx.report->push_back("    CONFLICT: " + path + " is changed by " + keepers + " but removed by " + removers + " -- kept");
        std::vector<const XNode*> kept = vers;
        for (const XNode*& v : kept)
            if (v && v->remove) v = nullptr;
        return MergeNode(base, kept, path, depth, ctx);
    }

    bool allSame = true;
    for (size_t c : changers)
        if (vers[c]->norm != vers[changers[0]]->norm) { allSame = false; break; }
    bool anyKids = base && !base->kids.empty();
    for (size_t c : changers) anyKids = anyKids || !vers[c]->kids.empty();

    // A single (or unanimous) change to a plain value, or an element the
    // game doesn't have, is taken as-is. A changed element WITH children is
    // still overlaid onto the game's version below, so a mod may ship just
    // the fields / list items it changes or adds -- whatever it leaves out
    // keeps the game's value. One with remove markers inside goes through
    // the descent too, so the markers are applied rather than copied.
    if (allSame && (!base || !anyKids) && !vers[changers[0]]->hasMarker)
        return vers[changers[0]]->raw;
    if (!anyKids)
    {
        std::string who;
        for (size_t c : changers) who += (who.empty() ? "" : " and ") + (*ctx.mods)[c].label;
        ctx.report->push_back("    CONFLICT: " + path + " is set differently by " + who + " -- using " + (*ctx.mods)[changers[0]].label);
        return vers[changers[0]]->raw;
    }

    // Descend: line up the children of every version by key.
    std::vector<const XNode*> parents;
    if (base) parents.push_back(base);
    for (size_t c : changers) parents.push_back(vers[c]);
    struct TagInfo { bool list; std::string keyField; };
    std::unordered_map<std::string, TagInfo> tagInfo;
    auto infoFor = [&](const std::string& tag) -> const TagInfo& {
        auto it = tagInfo.find(tag);
        if (it == tagInfo.end())
        {
            TagInfo ti;
            ti.list = IsListTag(tag, parents);
            if (ti.list) ti.keyField = KeyField(tag, parents);
            it = tagInfo.emplace(tag, ti).first;
        }
        return it->second;
    };
    auto keysOf = [&](const XNode* p) {
        std::vector<std::pair<std::string, const XNode*>> out;
        std::unordered_map<std::string, int> seen;
        for (const XNode& k : p->kids)
        {
            if (k.NotItem()) continue; // rules are applied below, never output
            const TagInfo& ti = infoFor(k.tag);
            std::string key = ti.list ? k.tag + '\x02' + Identity(k, ti.keyField) : k.tag;
            key += '\x01' + std::to_string(seen[key]++);
            out.push_back({key, &k});
        }
        return out;
    };

    struct Slot { const XNode* base = nullptr; std::vector<const XNode*> vers; std::string label; };
    std::vector<std::string> order;
    std::unordered_map<std::string, Slot> slots;
    auto slotFor = [&](const std::string& key, const XNode& n, const std::string* anchor) -> Slot& {
        auto it = slots.find(key);
        if (it != slots.end()) return it->second;
        InsertKey(order, key, anchor);
        Slot& s = slots[key];
        s.vers.assign(vers.size(), nullptr);
        const TagInfo& ti = infoFor(n.tag);
        s.label = ti.list ? n.tag + "[" + Identity(n, ti.keyField).substr(0, 48) + "]" : n.tag;
        return s;
    };
    if (base)
        for (auto& kn : keysOf(base)) slotFor(kn.first, *kn.second, nullptr).base = kn.second;
    for (size_t c : changers)
    {
        const std::string* prev = nullptr;
        for (auto& kn : keysOf(vers[c]))
        {
            slotFor(kn.first, *kn.second, prev).vers[c] = kn.second;
            if (!kn.second->remove) prev = &slots.find(kn.first)->first; // a removed element anchors nothing
        }
    }
    for (size_t c : changers)
    {
        std::vector<const XNode*> rules;
        for (const XNode& k : vers[c]->kids)
        {
            if (k.NotItem()) rules.push_back(&k);
        }
        if (rules.empty()) continue;
        std::vector<Target> targets;
        for (const std::string& key : order)
        {
            Slot& s = slots[key];
            const XNode* any = s.base;
            for (size_t i = 0; !any && i < s.vers.size(); i++) any = s.vers[i];
            if (any) targets.push_back({s.base, &s.vers, any->tag});
        }
        ApplyRules(c, rules, targets, path, ctx);
    }

    // Start tag: from a version that isn't self-closing.
    std::string start;
    for (size_t c : changers)
        if (vers[c]->startTag.size() < 2 || vers[c]->startTag.compare(vers[c]->startTag.size() - 2, 2, "/>") != 0) { start = vers[c]->startTag; break; }
    if (start.empty() && base && base->startTag.compare(base->startTag.size() - 2, 2, "/>") != 0) start = base->startTag;
    if (start.empty()) start = "<" + vers[changers[0]]->tag + ">";

    std::string out = start;
    for (const std::string& key : order)
    {
        const Slot& s = slots[key];
        std::string child = MergeNode(s.base, s.vers, path + " > " + s.label, depth + 1, ctx);
        if (!child.empty()) out += "\n" + Tabs(depth + 1) + child;
    }
    out += "\n" + Tabs(depth) + "</" + vers[changers[0]]->tag + ">";
    return out;
}
} // namespace

bool MergeXtbl(const std::string* base, const std::vector<XtblSource>& mods,
               std::string& out, std::vector<std::string>& report, std::string& err)
{
    const std::string& doc = base ? *base : *mods[0].text;
    Node docTable;
    std::vector<Entry> baseEntries;
    std::vector<std::vector<Entry>> modEntries(mods.size());
    if (base && !ParseTable(*base, docTable, baseEntries, err)) { err = "game's copy: " + err; return false; }
    for (size_t m = 0; m < mods.size(); m++)
    {
        Node table;
        if (!ParseTable(*mods[m].text, table, modEntries[m], err)) { err = mods[m].label + ": " + err; return false; }
        if (!base && m == 0) docTable = table;
    }

    // Line entries up by key: the game's order, with each mod's additions
    // placed after the entry they follow in that mod's file (InsertKey).
    struct Row { const XNode* base = nullptr; std::vector<const XNode*> vers; std::string name; };
    std::vector<std::string> order;
    std::unordered_map<std::string, Row> rows;
    auto rowFor = [&](const Entry& e, const std::string* anchor) -> Row& {
        auto it = rows.find(e.key);
        if (it != rows.end()) return it->second;
        InsertKey(order, e.key, anchor);
        Row& r = rows[e.key];
        r.vers.assign(mods.size(), nullptr);
        r.name = e.name;
        return r;
    };
    for (const Entry& e : baseEntries)
        if (!e.node.NotItem()) rowFor(e, nullptr).base = &e.node; // (the game's own tables have no rules)
    for (size_t m = 0; m < mods.size(); m++)
    {
        int changed = 0, added = 0, removed = 0;
        const std::string* prev = nullptr;
        for (const Entry& e : modEntries[m])
        {
            if (e.node.NotItem()) continue; // rules: applied below
            Row& r = rowFor(e, prev);
            if (!e.node.remove) prev = &rows.find(e.key)->first;
            r.vers[m] = &e.node;
            if (e.node.remove) removed++;
            else if (!r.base) added++;
            else if (e.node.norm != r.base->norm) changed++;
        }
        report.push_back("    " + mods[m].label + ": " + std::to_string(changed) + " entries changed, " +
                         std::to_string(added) + " added" + (removed ? ", " + std::to_string(removed) + " removed" : ""));
    }

    MergeCtx ctx;
    ctx.mods = &mods;
    ctx.report = &report;
    for (size_t m = 0; m < mods.size(); m++)
    {
        std::vector<const XNode*> rules;
        for (const Entry& e : modEntries[m])
        {
            if (e.node.NotItem()) rules.push_back(&e.node);
        }
        if (rules.empty()) continue;
        std::vector<Target> targets;
        for (const std::string& key : order)
        {
            Row& r = rows[key];
            const XNode* any = r.base;
            for (size_t i = 0; !any && i < r.vers.size(); i++) any = r.vers[i];
            if (any) targets.push_back({r.base, &r.vers, any->tag});
        }
        ApplyRules(m, rules, targets, "table", ctx);
    }

    out = doc.substr(0, docTable.innerStart);
    for (const std::string& key : order)
    {
        const Row& r = rows[key];
        std::string entry = MergeNode(r.base, r.vers, "entry '" + r.name + "'", 1, ctx);
        if (!entry.empty()) out += "\n\t" + entry;
    }
    for (const MergeCtx::Summary& s : ctx.summaries)
    {
        std::string line = "rule inside an `all` rule: " + s.what + " from " + mods[s.mod].label + " matched " +
                           std::to_string(s.hits) + " in " + std::to_string(s.placesHit) + " of " + std::to_string(s.places) + " places" +
                           (s.own ? " (+" + std::to_string(s.own) + " the mod lists itself, left to that)" : "");
        report.push_back(s.hits ? "    " + line : "    note: " + line);
    }
    out += "\n";
    out += doc.substr(docTable.innerEnd);
    return true;
}
