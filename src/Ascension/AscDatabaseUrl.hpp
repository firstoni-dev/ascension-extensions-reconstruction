#pragma once
#include <cstdint>
#include <string>

namespace AscDatabaseUrl
{
// Preserve legacy callers while routing to the current database. Its detail
// routes accept 1-9 decimal digits. Unknown legacy types open the database home.
inline bool Build(const std::string& query, std::string& url)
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
        url = std::string("https://coa-core.cc/") + route.path + id;
        return true;
    }
    const char* lists[] = {"items", "npcs", "quests", "achievements", "objects", "zones", "itemsets"};
    for (const char* list : lists)
        if (query == std::string("?") + list)
        {
            url = std::string("https://coa-core.cc/database/") + list;
            return true;
        }
    // There is no separate spell browse route or WeakAura sharing service.
    url = "https://coa-core.cc/database";
    return true;
}
}
