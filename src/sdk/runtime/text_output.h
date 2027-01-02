#pragma once

#include "sdk/runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace runtime
{
struct TextCluster
{
    std::size_t bytes = 0U;
    int advance = 0;
    bool break_before = false;
};

inline constexpr std::uint32_t kTextOutputABIVersion = 1U;

/// Pure C/POD localization and text rendering vtable safe to cross DSO boundaries.
struct TextOutputApi
{
    std::uint32_t struct_size = sizeof(TextOutputApi);
    std::uint32_t abi_version = kTextOutputABIVersion;
    void* ctx = nullptr;

    bool (*contains)(const void* ctx, const char* prefix,
                     std::size_t prefix_len) noexcept = nullptr;
    AbiStringSlice (*lookup)(const void* ctx, const char* key,
                             std::size_t key_len) noexcept = nullptr;
    TextCluster (*measure_next)(const void* ctx, const char* text,
                                std::size_t text_len) noexcept = nullptr;
    bool (*draw)(void* ctx, const char* text, std::size_t text_len, int x, int y, int width,
                 int height, int palette) noexcept = nullptr;

    bool (*has_outline)(const void* ctx) noexcept = nullptr;

    [[nodiscard]] bool HasOutline() const noexcept
    {
        return struct_size >= sizeof(TextOutputApi) && has_outline && has_outline(ctx);
    }

    [[nodiscard]] bool Contains(std::string_view prefix) const noexcept
    {
        return contains != nullptr && contains(ctx, prefix.data(), prefix.size());
    }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const noexcept
    {
        return lookup != nullptr ? lookup(ctx, key.data(), key.size()).AsStringView()
                                 : std::string_view{};
    }

    [[nodiscard]] TextCluster MeasureNext(std::string_view text) const noexcept
    {
        return measure_next != nullptr ? measure_next(ctx, text.data(), text.size())
                                       : TextCluster{};
    }

    [[nodiscard]] bool Draw(std::string_view text, int x, int y, int width, int height,
                            int palette = 0) const noexcept
    {
        return draw != nullptr && draw(ctx, text.data(), text.size(), x, y, width, height, palette);
    }
};

/// In-process C++ interface adapted to/from TextOutputApi on each side of the DSO boundary.
class TextOutput
{
public:
    virtual ~TextOutput() = default;

    [[nodiscard]] virtual bool HasOutline() const { return false; }

    [[nodiscard]] virtual bool Contains(std::string_view prefix) const = 0;
    [[nodiscard]] virtual std::string_view Lookup(std::string_view key) const = 0;
    [[nodiscard]] virtual TextCluster MeasureNext(std::string_view text) const = 0;
    virtual bool Draw(std::string_view text, int x, int y, int width, int height,
                      int palette = 0) = 0;
};

[[nodiscard]] inline TextOutputApi MakeTextOutputApi(TextOutput& output) noexcept
{
    return TextOutputApi{
        .ctx = &output,
        .contains = [](const void* ctx, const char* prefix, std::size_t prefix_len) noexcept -> bool
        {
            const auto* self = static_cast<const TextOutput*>(ctx);
            return self != nullptr &&
                   self->Contains(prefix != nullptr ? std::string_view(prefix, prefix_len)
                                                    : std::string_view{});
        },
        .lookup = [](const void* ctx, const char* key,
                     std::size_t key_len) noexcept -> AbiStringSlice
        {
            const auto* self = static_cast<const TextOutput*>(ctx);
            if (self == nullptr)
            {
                return {};
            }
            return AbiStringSlice::FromStringView(
                self->Lookup(key != nullptr ? std::string_view(key, key_len) : std::string_view{}));
        },
        .measure_next = [](const void* ctx, const char* text,
                           std::size_t text_len) noexcept -> TextCluster
        {
            const auto* self = static_cast<const TextOutput*>(ctx);
            if (self == nullptr)
            {
                return {};
            }
            return self->MeasureNext(text != nullptr ? std::string_view(text, text_len)
                                                     : std::string_view{});
        },
        .draw = [](void* ctx, const char* text, std::size_t text_len, int x, int y, int width,
                   int height, int palette) noexcept -> bool
        {
            auto* self = static_cast<TextOutput*>(ctx);
            return self != nullptr && self->Draw(text != nullptr ? std::string_view(text, text_len)
                                                                 : std::string_view{},
                                                 x, y, width, height, palette);
        },
        .has_outline = [](const void* ctx) noexcept
        { return ctx != nullptr && static_cast<const TextOutput*>(ctx)->HasOutline(); },
    };
}

static_assert(std::is_standard_layout_v<TextCluster> && std::is_trivially_copyable_v<TextCluster>);
static_assert(std::is_standard_layout_v<TextOutputApi> &&
              std::is_trivially_copyable_v<TextOutputApi>);

} // namespace runtime
