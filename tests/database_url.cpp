#include <Ascension/AscDatabaseUrl.hpp>
#include <cstring>
#include <iostream>
// stdin: one query per line. argv[1] "base": each line is a configured site value; prints Base(value).
// argv[1] anything else: the configured site for every query (through Base).
int main(int argc, char** argv)
{
    const bool baseMode = argc > 1 && std::strcmp(argv[1], "base") == 0;
    const std::string base = argc > 1 && !baseMode ? AscDatabaseUrl::Base(argv[1]) : AscDatabaseUrl::kDefaultBase;
    std::string query;
    while (std::getline(std::cin, query))
    {
        if (baseMode)
        {
            std::cout << AscDatabaseUrl::Base(query.c_str()) << '\n';
            continue;
        }
        std::string url;
        std::cout << (AscDatabaseUrl::Build(base, query, url) ? url : "<invalid>") << '\n';
    }
}
