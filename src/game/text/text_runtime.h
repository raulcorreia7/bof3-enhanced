#pragma once

#include "game/text/text_inventory.h"
#include "game/text/text_layout.h"
#include "game/text/text_provider.h"
#include "game/text_presentation.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{

struct EmiTocEntry;

class TextRuntime final : public TextPresentation
{
public:
    static constexpr int kDefaultViewportWidth = TextBoxMetrics::kViewportWidth;

    explicit TextRuntime(runtime::TextOutputApi& output, int right = kDefaultViewportWidth,
                         std::string_view serial = kDefaultTextRegionSerial)
        : m_output(output), m_layout(right), m_serial(serial)
    {
    }

    void Load(std::string_view path, std::span<const std::uint8_t> archive, std::size_t entry,
              TextNameSource names = nullptr);
    void Forget(std::uint32_t address, std::size_t size);
    void Clear() noexcept;
    void Observe(const std::uint8_t* source, TextRequest request) override;
    [[nodiscard]] const TextCell* CellAt(const std::uint8_t* source) const override;
    [[nodiscard]] int Right(int y, int style) const override;
    bool DrawGlyph(TextPosition position) override;
    bool Draw(const TextCell& cell, TextPosition position) override;
    void CoverWindow(runtime::TextRect bounds, std::uint8_t flags) override;
    void CoverFrame(TextFrameSprite sprite) override;

    void SetFrames(std::unique_ptr<TextWindowFrames> frames) noexcept
    {
        m_frames = std::move(frames);
    }

    [[nodiscard]] bool HasFrames() const noexcept { return m_frames != nullptr; }

    [[nodiscard]] TextBoxMetrics& Layout() noexcept { return m_layout; }

    [[nodiscard]] const TextBoxMetrics& Layout() const noexcept { return m_layout; }

private:
    struct Message
    {
        int family;
        int group;
        std::uintptr_t native = 0;
        std::vector<std::uint8_t> original;
        std::map<std::size_t, TextReplacement> translations;
        const TextReplacement* selected = nullptr;

        [[nodiscard]] inline bool Matches(std::uintptr_t base, std::size_t offset,
                                          bool continuing) const;
    };

    struct Source
    {
        std::uintptr_t base = 0;
        Message* message = nullptr;
    };

    void LoadTable(const DiscTextTable& table, const EmiTocEntry& row,
                   std::span<const std::uint8_t> archive, TextNameSource names);
    void IndexSources();
    [[nodiscard]] inline Source Locate(const std::uint8_t* text) const;

    const runtime::TextOutputApi& m_output;
    std::unique_ptr<TextWindowFrames> m_frames;
    TextBoxMetrics m_layout;
    std::string m_serial;
    std::map<std::uint32_t, Message> m_messages;
    std::vector<Source> m_sources;
    mutable Source m_current{};
    mutable int m_active_family = static_cast<int>(TextFamily::Unknown);
};

} // namespace bof3
