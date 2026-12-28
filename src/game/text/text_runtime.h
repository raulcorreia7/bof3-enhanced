#pragma once

#include "console/gpu/video.h"
#include "game/hooks.h"
#include "game/text/text_provider.h"

#include "runtime/text_output.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace bof3
{
class TextRuntime final : public TextPresentation
{
public:
    explicit TextRuntime(runtime::TextOutput& output, int right = psx::kRetailViewportWidth)
        : m_output(output), m_right(right)
    {
    }

    void Load(std::string_view path, std::span<const std::uint8_t> archive, std::size_t entry);
    void Forget(std::uint32_t address, std::size_t size);
    void Observe(const std::uint8_t* source, TextRequest request) override;
    [[nodiscard]] const TextCell* Find(const std::uint8_t* source, int style) const override;
    [[nodiscard]] int Right(int y, int style) const override;
    bool Draw(const TextCell& cell, TextPosition position) override;

private:
    struct Message
    {
        int family;
        int group;
        std::vector<std::uint8_t> original;
        std::map<std::size_t, TextReplacement> translations;
        const TextReplacement* selected = nullptr;
    };

    struct FindCache
    {
        const std::uint8_t* host = nullptr;
        std::size_t size = 0U;
        const Message* message = nullptr;
        const std::uint8_t* last_source = nullptr;
    };

    runtime::TextOutput& m_output;
    int m_right;
    std::map<std::uint32_t, Message> m_messages;
    mutable FindCache m_find_cache{};
};
}
