#pragma once

#include "sdk/runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace runtime
{
struct TextRect
{
    int x;
    int y;
    int width;
    int height;

    bool operator==(const TextRect&) const = default;
};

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
    void (*occlude)(void* ctx, TextRect rect) noexcept = nullptr;

    [[nodiscard]] bool HasOutline() const noexcept
    {
        return struct_size >= offsetof(TextOutputApi, has_outline) + sizeof(has_outline) &&
               has_outline && has_outline(ctx);
    }

    [[nodiscard]] auto Occluder() const noexcept
    {
        if (struct_size < offsetof(TextOutputApi, occlude) + sizeof(occlude))
        {
            return decltype(occlude){};
        }
        return occlude;
    }

    /// Cover previously submitted text in the current frame, in source pixels.
    void CoverEarlierText(TextRect rect) const noexcept
    {
        if (auto cover = Occluder())
        {
            cover(ctx, rect);
        }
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

/// Host interface for building a TextOutputApi.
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
                   self->Contains(AbiStringSlice{prefix, prefix_len}.AsStringView());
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
                self->Lookup(AbiStringSlice{key, key_len}.AsStringView()));
        },
        .measure_next = [](const void* ctx, const char* text,
                           std::size_t text_len) noexcept -> TextCluster
        {
            const auto* self = static_cast<const TextOutput*>(ctx);
            if (self == nullptr)
            {
                return {};
            }
            return self->MeasureNext(AbiStringSlice{text, text_len}.AsStringView());
        },
        .draw = [](void* ctx, const char* text, std::size_t text_len, int x, int y, int width,
                   int height, int palette) noexcept -> bool
        {
            auto* self = static_cast<TextOutput*>(ctx);
            return self != nullptr && self->Draw(AbiStringSlice{text, text_len}.AsStringView(), x,
                                                 y, width, height, palette);
        },
        .has_outline = [](const void* ctx) noexcept
        { return ctx != nullptr && static_cast<const TextOutput*>(ctx)->HasOutline(); },
    };
}

static_assert(std::is_standard_layout_v<TextRect> && std::is_trivially_copyable_v<TextRect>);
static_assert(std::is_standard_layout_v<TextCluster> && std::is_trivially_copyable_v<TextCluster>);
static_assert(std::is_standard_layout_v<TextOutputApi> &&
              std::is_trivially_copyable_v<TextOutputApi>);

} // namespace runtime
