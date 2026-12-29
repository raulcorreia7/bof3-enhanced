#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace runtime
{
enum class PreviewCaster : std::uint8_t
{
    Ryu,
    Whelp,
    Dragon,
    Nina,
    Momo,
    Rei,
    Peco,
    Garr,
    Boss
};

inline constexpr std::array<std::string_view, 9> kPreviewCasters{
    "Ryu", "Whelp", "Dragon", "Nina", "Momo", "Rei", "Peco", "Garr", "Boss"};
inline constexpr std::array kStandaloneEffects{2, 80, 111, 113, 145, 146, 213};

struct BattlePreview
{
    int ability = -1;
    int bmagic = -1;
    int encounter = -1;
    int area = -1;
    int formation = -1;
    PreviewCaster caster = PreviewCaster::Ryu;
    bool loop = false;
};

class ISimSetup
{
public:
    ISimSetup() = default;
    virtual ~ISimSetup() = default;

    ISimSetup(const ISimSetup&) = delete;
    ISimSetup& operator=(const ISimSetup&) = delete;
    ISimSetup(ISimSetup&&) = delete;
    ISimSetup& operator=(ISimSetup&&) = delete;

    virtual bool Load(const std::filesystem::path& path, std::string& error) = 0;
    [[nodiscard]] virtual bool Active() const noexcept = 0;
    virtual bool Apply() = 0;
};
} // namespace runtime
