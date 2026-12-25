#pragma once

// Heterogeneous dense string map and set (zero-allocation std::string_view lookup).

#include <ankerl/unordered_dense.h>

#include <functional>
#include <string>
#include <string_view>

namespace core::memory
{

struct StringHash : ankerl::unordered_dense::hash<std::string_view>
{
    using is_transparent = void;
};

template <class Value>
using StringMap = ankerl::unordered_dense::map<std::string, Value, StringHash, std::equal_to<>>;

using StringSet = ankerl::unordered_dense::set<std::string, StringHash, std::equal_to<>>;

} // namespace core::memory
