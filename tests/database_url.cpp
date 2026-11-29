#include <Ascension/AscDatabaseUrl.hpp>
#include <iostream>
int main()
{
    std::string query;
    while (std::getline(std::cin, query))
    {
        std::string url;
        std::cout << (AscDatabaseUrl::Build(query, url) ? url : "<invalid>") << '\n';
    }
}
