#pragma once

#include "game/hooks.h"
#include "game/text/text_provider.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace game
{
class TextRuntime final : public TextPresentation
{
public:
    class Output : public TextLocale
    {
    public:
        virtual bool Submit(const TextCell& cell, TextPosition position) = 0;
        [[nodiscard]] virtual int Right(int y, int style) const = 0;
    };

    explicit TextRuntime(Output& output) : m_output(output) {}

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

    Output& m_output;
    std::map<std::uint32_t, Message> m_messages;
};
}
