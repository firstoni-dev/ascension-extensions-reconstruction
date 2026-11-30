#pragma once
#include <cstdint>
#include <string>

// Divergence from the original (IMPROVEMENTS.md "Database links"): FUN_10a4ebc0 opened the fixed site
// https://db.ascension.gg/ + the Lua argument. That site is gone. The site is now the CVar
// ascensionDatabaseURL (default kDefaultBase), and legacy wowhead-style queries are translated to the
// coa-core.cc routes below.
namespace AscDatabaseUrl
{
const char* const kCVar = "ascensionDatabaseURL";
const char* const kDefaultBase = "https://coa-core.cc/";

// The CVar can also be set by the server (SMSG 0x668), so only an http(s) URL without whitespace,
// quotes or control characters is accepted; anything else falls back to kDefaultBase.
inline std::string Base(const char* configured)
{
    std::string base = configured ? configured : "";
    const bool https = base.compare(0, 8, "https://") == 0, http = base.compare(0, 7, "http://") == 0;
    if ((!https && !http) || base.size() <= (https ? 8u : 7u))
        return kDefaultBase;
    for (char c : base)
        if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F || c == '"' || c == '\'' || c == '<' || c == '>'
            || c == '\\' || c == '^' || c == '`' || c == '{' || c == '|' || c == '}')
            return kDefaultBase;
    if (base.back() != '/')
        base += '/';
    return base;
}

// Preserve legacy callers while routing to the current database. Its detail
// routes accept 1-9 decimal digits. Unknown legacy types open the database home.
inline bool Build(const std::string& base, const std::string& query, std::string& url)
{
    struct Route { const char* query; const char* path; };
    const Route routes[] = {{"?npc=", "npcs/"}, {"?quest=", "quests/"}, {"?item=", "items/"},
        {"?spell=", "spells/"}, {"?achievement=", "achievements/"}, {"?object=", "objects/"},
        {"?zone=", "zones/"}, {"?itemset=", "itemsets/"}};
    for (const Route& route : routes)
    {
        const std::string prefix(route.query);
        if (query.compare(0, prefix.size(), prefix) != 0)
            continue;
        const std::string id = query.substr(prefix.size());
        if (id.empty() || id.size() > 9)
            return false;
        std::uint32_t value = 0;
        for (char c : id)
        {
            if (c < '0' || c > '9')
                return false;
            const std::uint32_t digit = static_cast<std::uint32_t>(c - '0');
            if (value > (UINT32_MAX - digit) / 10)
                return false;
            value = value * 10 + digit;
        }
        if (!value)
            return false;
        url = base + route.path + id;
        return true;
    }
    const char* lists[] = {"items", "npcs", "quests", "achievements", "objects", "zones", "itemsets"};
    for (const char* list : lists)
        if (query == std::string("?") + list)
        {
            url = base + "database/" + list;
            return true;
        }
    // There is no separate spell browse route or WeakAura sharing service.
    url = base + "database";
    return true;
}

inline bool Build(const std::string& query, std::string& url) { return Build(kDefaultBase, query, url); }
}
