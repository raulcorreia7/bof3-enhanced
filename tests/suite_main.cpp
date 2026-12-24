#define DOCTEST_CONFIG_IMPLEMENT
#include "suite.h"

#include <cstdio>
#include <doctest.h>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc > 1 && argv[1][0] != '-')
    {
        const std::string_view name = argv[1];
        for (const test_suite::Entry* entry = test_suite::Entry::First(); entry != nullptr;
             entry = entry->next)
        {
            if (entry->name == name)
            {
                return entry->run(argc - 1, argv + 1);
            }
        }
        std::fprintf(stderr, "unknown test entry '%s'; registered entries:\n", argv[1]);
        for (const test_suite::Entry* entry = test_suite::Entry::First(); entry != nullptr;
             entry = entry->next)
        {
            std::fprintf(stderr, "  %.*s\n", static_cast<int>(entry->name.size()),
                         entry->name.data());
        }
        return 2;
    }
    return doctest::Context(argc, argv).run();
}
