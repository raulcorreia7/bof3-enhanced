#pragma once

#include <string_view>

namespace test_suite
{

using RunFn = int (*)(int argc, char** argv);

// A named, self-registering test entry point. Suite executables run one entry as
// `<suite> <name> [args...]` (argv[0] is then the entry name) and fall back to doctest otherwise.
class Entry
{
public:
    Entry(std::string_view entry_name, RunFn entry_run) noexcept
        : name(entry_name), run(entry_run), next(Head())
    {
        Head() = this;
    }

    Entry(const Entry&) = delete;
    Entry& operator=(const Entry&) = delete;

    [[nodiscard]] static const Entry* First() noexcept { return Head(); }

    std::string_view name;
    RunFn run;
    const Entry* next;

private:
    static const Entry*& Head() noexcept
    {
        static const Entry* head = nullptr;
        return head;
    }
};

} // namespace test_suite
