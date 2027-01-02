#pragma once

#include "games/bof3/text/text_inventory.h"
#include "games/bof3/text/text_layout.h"
#include "games/bof3/text/text_provider.h"
#include "games/bof3/text_presentation.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class TextOutput;
} // namespace runtime

namespace bof3
{

class TextRuntime final : public TextPresentation
{
public:
    static constexpr int kDefaultViewportWidth = TextBoxMetrics::kViewportWidth;

    explicit TextRuntime(runtime::TextOutput& output, int right = kDefaultViewportWidth,
                         std::string_view serial = kDefaultTextRegionSerial)
        : m_output(output), m_layout(right), m_serial(serial)
    {
    }

    void Load(std::string_view path, std::span<const std::uint8_t> archive, std::size_t entry);
    void Forget(std::uint32_t address, std::size_t size);
    void Clear() noexcept;
    void Observe(const std::uint8_t* source, TextRequest request) override;
    [[nodiscard]] const TextCell* Find(const std::uint8_t* source, int style) const override;
    [[nodiscard]] int Right(int y, int style) const override;
    bool DrawGlyph(TextPosition position) override;
    bool Draw(const TextCell& cell, TextPosition position) override;

    [[nodiscard]] TextBoxMetrics& Layout() noexcept { return m_layout; }

    [[nodiscard]] const TextBoxMetrics& Layout() const noexcept { return m_layout; }

    void SetSerial(std::string_view serial) { m_serial.assign(serial); }

    [[nodiscard]] std::string_view Serial() const noexcept { return m_serial; }

    void SetContentRevision(std::uint64_t revision) noexcept { m_content_revision = revision; }

    [[nodiscard]] std::uint64_t ContentRevision() const noexcept { return m_content_revision; }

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
    TextBoxMetrics m_layout;
    std::string m_serial;
    std::uint64_t m_content_revision = 0U;
    std::map<std::uint32_t, Message> m_messages;
    mutable FindCache m_find_cache{};
    mutable int m_active_family = static_cast<int>(TextFamily::Unknown);
};

} // namespace bof3
