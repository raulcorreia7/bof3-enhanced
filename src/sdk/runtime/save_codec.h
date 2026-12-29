#pragma once

#include "sdk/runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace runtime
{

enum class SaveFormat : std::uint8_t
{
    TOML = 0,
    JSON = 1,
};

inline constexpr std::uint32_t kSaveSlotCodecABIVersion = 1U;

/// Pure C/POD save slot codec vtable safe to cross DSO boundaries without shared STL/CRT state.
struct SaveSlotCodecApi
{
    std::uint32_t struct_size = sizeof(SaveSlotCodecApi);
    std::uint32_t abi_version = kSaveSlotCodecABIVersion;
    const void* ctx = nullptr;

    const char* (*default_slot_filename)(const void* ctx) noexcept = nullptr;
    bool (*matches_filename)(const void* ctx, const char* filename,
                             std::size_t filename_len) noexcept = nullptr;
    bool (*export_block)(const void* ctx, const std::uint8_t* block, std::size_t block_size,
                         int slot, const char* filename, std::size_t filename_len,
                         SaveFormat format, AbiBufferSink out_text) noexcept = nullptr;
    bool (*import_block)(const void* ctx, const char* text, std::size_t text_len, SaveFormat format,
                         std::uint8_t* block, std::size_t block_size, int* io_slot,
                         AbiBufferSink out_filename, AbiBufferSink out_error) noexcept = nullptr;

    [[nodiscard]] std::string_view DefaultSlotFilename() const noexcept
    {
        const char* name = default_slot_filename != nullptr ? default_slot_filename(ctx) : nullptr;
        return name != nullptr ? std::string_view(name) : std::string_view{};
    }

    [[nodiscard]] bool MatchesFilename(std::string_view filename) const noexcept
    {
        return matches_filename != nullptr &&
               matches_filename(ctx, filename.data(), filename.size());
    }

    [[nodiscard]] std::string ExportBlock(std::span<const std::uint8_t> block, int slot,
                                          std::string_view filename, SaveFormat format) const
    {
        std::string out;
        if (export_block != nullptr)
        {
            (void)export_block(ctx, block.data(), block.size(), slot, filename.data(),
                               filename.size(), format, MakeStringSink(out));
        }
        return out;
    }

    [[nodiscard]] bool ImportBlock(std::string_view text, SaveFormat format,
                                   std::span<std::uint8_t> block, int& io_slot,
                                   std::string& io_filename, std::string& error_out) const
    {
        if (import_block == nullptr)
        {
            error_out = "save slot codec import callback is null";
            return false;
        }
        return import_block(ctx, text.data(), text.size(), format, block.data(), block.size(),
                            &io_slot, MakeStringSink(io_filename), MakeStringSink(error_out));
    }
};

static_assert(std::is_standard_layout_v<SaveSlotCodecApi> &&
              std::is_trivially_copyable_v<SaveSlotCodecApi>);

} // namespace runtime
