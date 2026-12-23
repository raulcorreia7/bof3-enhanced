#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace psx
{

class IDiscSource;

struct DiscCatalogEntry
{
    std::string_view path;
    std::uint32_t lba;
    std::uint32_t size;
    std::string_view sha1;
    bool raw_xa;
};

struct DiscCatalog
{
    std::string_view serial;
    std::span<const DiscCatalogEntry> files;
};

// Checked replacements for disc data also compiled into native overlays.
// Each byte view lives as long as its mounted archive.
struct NativeAsset
{
    std::uint32_t key = 0;
    std::span<const std::uint8_t> bytes{};
};

} // namespace psx
