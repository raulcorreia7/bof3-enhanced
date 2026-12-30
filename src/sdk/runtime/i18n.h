#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace runtime
{

struct LocalizationArg
{
    enum class Kind : std::uint8_t
    {
        String,
        Int,
    };

    std::string_view name;
    Kind kind = Kind::String;
    std::string_view string_value;
    std::int64_t int_value = 0;

    [[nodiscard]] static constexpr LocalizationArg String(std::string_view arg_name,
                                                          std::string_view value) noexcept
    {
        return LocalizationArg{
            .name = arg_name,
            .kind = Kind::String,
            .string_value = value,
            .int_value = 0,
        };
    }

    [[nodiscard]] static constexpr LocalizationArg Int(std::string_view arg_name,
                                                       std::int64_t value) noexcept
    {
        return LocalizationArg{
            .name = arg_name,
            .kind = Kind::Int,
            .string_value = {},
            .int_value = value,
        };
    }
};

// Additive localization interface; leaves IModLocalization virtual layout untouched.
class IModLocalizationI18n
{
public:
    IModLocalizationI18n() = default;
    virtual ~IModLocalizationI18n() = default;

    IModLocalizationI18n(const IModLocalizationI18n&) = delete;
    IModLocalizationI18n& operator=(const IModLocalizationI18n&) = delete;

protected:
    IModLocalizationI18n(IModLocalizationI18n&&) noexcept = default;
    IModLocalizationI18n& operator=(IModLocalizationI18n&&) noexcept = default;

public:
    [[nodiscard]] virtual std::string_view ActiveLocale() const noexcept = 0;
    [[nodiscard]] virtual std::uint64_t ContentRevision() const noexcept = 0;
    [[nodiscard]] virtual std::uint64_t GlyphFontRevision() const noexcept = 0;
    [[nodiscard]] virtual std::string_view Text(std::string_view id,
                                                std::string_view fallback) const = 0;
    [[nodiscard]] virtual std::string Format(std::string_view id,
                                             std::span<const LocalizationArg> args,
                                             std::string_view fallback) const = 0;
};

} // namespace runtime
