#include "console/cdrom/disc.h"

#include "engine/asset_mount.h"
#include "engine/pack_archive.h"
#include "engine/settings/options.h"
#include "runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
engine::Options Parse(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& arg : args)
    {
        argv.push_back(arg.data());
    }
    return engine::ParseOptions(static_cast<int>(argv.size()), argv.data());
}

bool Profiles()
{
    const auto options = Parse(
        {"game", "--config", "pack:profile.toml", "--pack", "base.pk4", "--pack=override.pk4"});
    if (!options.parse_error.empty() || !options.pack_files ||
        !engine::ResolveConfigPath(options, "user", "settings").empty())
    {
        return false;
    }
    constexpr unsigned kOverrideWidth = 800;
    const auto settings = engine::ReadLaunchSettings(options, {});
    if (settings.window_width != kOverrideWidth || !settings.disc.empty() ||
        settings.memcard_slot1 != engine::Settings{}.memcard_slot1)
    {
        return false;
    }
    std::array<std::byte, 2> bytes{};
    constexpr std::byte kLast{0xff};
    const engine::PackSet& files = *options.pack_files;
    const auto read = files.Read("DATA\\FILE.EMI;1", 1, bytes);
    return read && *read == bytes.size() && bytes.front() == std::byte{1} && bytes.back() == kLast;
}

machine::Game AssetGame()
{
    machine::Game game;
    game.resolve_asset = [](std::string_view path, std::size_t entry, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = psx::kSectorSize;
        constexpr std::uint32_t kPayloadSize = 3;
        size = kPayloadSize;
        return path == "BIN/PAGE" && entry == 1;
    };
    return game;
}

bool VirtualReads()
{
    auto game = AssetGame();
    std::vector<engine::AssetReplacement> entries;
    if (engine::ReadAssets("bad", entries) || !engine::ReadAssets("loose", entries) ||
        entries.size() != 1)
    {
        return false;
    }
    auto disc = psx::OpenExtractedTree("disc", "BOOT");
    std::string hash;
    std::string error;
    const auto mount = [&] { return engine::MountAssets(game, disc, entries, hash, error); };
    if (!disc)
    {
        return false;
    }
    const auto file = disc->TimingExtent("BIN/PAGE");
    std::array<std::uint8_t, psx::kRawSectorSize> before{};
    std::array<std::uint8_t, psx::kRawSectorSize> after{};
    if (!file || !disc->ReadSector(file->lba + 1U, before.data()))
    {
        return false;
    }
    entries.front().bytes = {'a', 'b', 'c'};
    if (!mount() || !disc->ReadSector(file->lba + 1U, after.data()) || before != after)
    {
        return false;
    }
    const auto timing = disc->TimingExtent("BIN/PAGE");
    if (!timing || timing->lba != file->lba || timing->size != file->size)
    {
        return false;
    }
    entries.push_back(entries.front());
    entries.back().entry = 2;
    game.resolve_asset = [](std::string_view, std::size_t, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = psx::kSectorSize;
        size = 3;
        return true;
    };
    return !mount() && disc->ReadSector(file->lba + 1U, after.data()) && before == after;
}

bool CheckBatch(psx::IDiscSource& disc, std::span<const engine::AssetReplacement> entries)
{
    const auto data = disc.ReadFile("BIN/BATCH");
    return data && std::ranges::all_of(
                       entries,
                       [&](const auto& entry)
                       {
                           const auto offset = (entry.entry + 1U) * psx::kSectorSize;
                           return offset < data->size() && (*data)[offset] == entry.bytes.front();
                       });
}

bool BatchAssets()
{
    auto game = AssetGame();
    game.resolve_asset = [](std::string_view, std::size_t entry, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = static_cast<std::uint32_t>(entry + 1U) * psx::kSectorSize;
        size = 1;
        return true;
    };
    std::vector<engine::AssetReplacement> entries;
    constexpr std::size_t kBatchCount = 65;
    if (!engine::ReadAssets("batch.pk4", entries) || entries.size() != kBatchCount)
    {
        return false;
    }
    std::string first;
    for (int pass = 0; pass < 2; ++pass)
    {
        auto disc = psx::OpenExtractedTree("batch", "BOOT");
        std::string fingerprint;
        std::string error;
        if (!engine::MountAssets(game, disc, entries, fingerprint, error) || fingerprint.empty() ||
            (pass != 0 && first != fingerprint))
        {
            return false;
        }
        first = fingerprint;
        if (!CheckBatch(*disc, entries))
        {
            return false;
        }
        std::ranges::reverse(entries);
    }
    return true;
}

bool Assets()
{
    const auto options = Parse({"game", "--asset-pack", "assets.pk4"});
    auto disc = psx::OpenExtractedTree("disc", "BOOT");
    std::vector<engine::AssetReplacement> entries;
    if (!disc || !engine::ReadAssets(options.asset_pack, entries) || entries.size() != 1)
    {
        return false;
    }
    const auto game = AssetGame();
    const auto original = disc->ReadFile("BIN/PAGE");
    if (!original)
    {
        return false;
    }
    std::string hash;
    std::string error;
    const auto mount = [&] { return engine::MountAssets(game, disc, entries, hash, error); };
    entries.push_back(entries.front());
    if (mount() || !hash.empty() || original != disc->ReadFile("BIN/PAGE"))
    {
        return false;
    }
    entries.pop_back();
    auto& asset = entries.front();
    const auto digest = asset.sha256;
    asset.sha256 = "wrong";
    if (mount())
    {
        return false;
    }
    asset.sha256 = digest;
    asset.bytes.pop_back();
    if (mount())
    {
        return false;
    }
    asset.bytes.push_back('z');
    if (!mount() || hash.empty())
    {
        return false;
    }
    constexpr std::array<std::uint32_t, 3> kSlots{10, 20, 30};
    disc->BindSlotLbas(kSlots);
    const auto patched = disc->ReadFile("BIN/PAGE");
    auto expected = *original;
    expected.resize(psx::kSectorSize);
    expected.insert(expected.end(), {'x', 'y', 'z', '!'});
    return patched == expected && BatchAssets() && VirtualReads();
}

bool Rejections()
{
    for (const auto* pack : {"clash.pk4", "escape.pk4", "missing.pk4", "profile.toml"})
    {
        if (Parse({"game", "--pack", pack}).parse_error.empty())
        {
            return false;
        }
    }
    for (const auto* path : {"pack:../profile.toml", "pack:/profile.toml", "pack:C:/profile.toml",
                             "pack:nul.toml", "pack:large.toml", "pack:missing", "pack:"})
    {
        if (Parse({"game", "--pack", "base.pk4", "--config", path}).parse_error.empty())
        {
            return false;
        }
    }
    const auto bomb = Parse({"game", "--pack", "bomb.pk4", "--config", "pack:profile.toml"});
    const auto bad = Parse(
        {"game", "--pack", "base.pk4", "--pack", "damaged.pk4", "--config", "pack:profile.toml"});
    const auto vanilla =
        Parse({"game", "--vanilla", "--pack", "missing.pk4", "--config", "pack:profile.toml"});
    return !bomb.parse_error.empty() && !bad.parse_error.empty() && vanilla.parse_error.empty() &&
           !vanilla.packed_config &&
           !Parse({"game", "--config", "pack:profile.toml"}).parse_error.empty();
}

bool BuildTestVirtualArchive(std::span<const std::uint8_t> base,
                             std::span<const machine::ArchiveEntryOverride> overrides,
                             std::vector<std::uint8_t>& out, std::string& /*error*/)
{
    if (overrides.size() != 1U || overrides[0].entry != 1U)
    {
        return false;
    }
    out.assign(psx::kSectorSize, 0U);
    std::ranges::copy(base.first(std::min<std::size_t>(base.size(), psx::kSectorSize)),
                      out.begin());
    out.insert(out.end(), overrides[0].bytes.begin(), overrides[0].bytes.end());
    return true;
}

std::uint32_t s_vemi_mapped_slot = 0U;
std::uint32_t s_vemi_mapped_lba = 0U;

const machine::NativeHookSeamOps& TestVemiHookOps() noexcept
{
    static const machine::NativeHookSeamOps s_ops{
        .set_emi_slot_lba =
            [](std::uint32_t emi_id, std::uint32_t lba) noexcept
        {
            s_vemi_mapped_slot = emi_id;
            s_vemi_mapped_lba = lba;
        },
        .clear_emi_slot_lbas =
            []() noexcept
        {
            s_vemi_mapped_slot = 0U;
            s_vemi_mapped_lba = 0U;
        },
    };
    return s_ops;
}

bool VariableSizeVirtualEmiMount()
{
    s_vemi_mapped_slot = 0U;
    s_vemi_mapped_lba = 0U;
    const auto options = Parse({"game", "--asset-pack", "assets.pk4"});
    auto disc = psx::OpenExtractedTree("disc", "BOOT");
    const auto orig_file = disc ? disc->Find("BIN/PAGE") : std::nullopt;
    std::vector<engine::AssetReplacement> entries;
    if (!orig_file || !engine::ReadAssets(options.asset_pack, entries) || entries.empty())
    {
        return false;
    }
    const auto orig_end = disc->TotalSectors();
    constexpr std::size_t kGrownSize = std::size_t{psx::kSectorSize} * 2UZ;
    entries.front().bytes.assign(kGrownSize, std::uint8_t{0xABU});

    machine::Game game = AssetGame();
    game.build_virtual_archive = &BuildTestVirtualArchive;
    game.native_hooks = &TestVemiHookOps();

    std::string hash;
    std::string error;
    if (!engine::MountAssets(game, disc, std::move(entries), hash, error) || hash.empty())
    {
        return false;
    }
    const auto vfile = disc->Find("BIN/PAGE");
    if (!vfile || vfile->lba != orig_end || vfile->size != psx::kSectorSize + kGrownSize)
    {
        return false;
    }
    const std::array<std::uint32_t, 3> slots{10U, orig_file->lba, 30U};
    disc->BindSlotLbas(slots);
    const auto rebuilt = disc->ReadFile("BIN/PAGE");
    return s_vemi_mapped_slot == 1U && s_vemi_mapped_lba == vfile->lba && rebuilt.has_value() &&
           rebuilt->size() == vfile->size && (*rebuilt)[psx::kSectorSize] == 0xABU &&
           rebuilt->back() == 0xABU;
}

}

int main()
{
    if (!Profiles() || !Rejections() || !Assets() || !VariableSizeVirtualEmiMount())
    {
        std::fputs("PK4 settings or validation failed\n", stderr);
        return 1;
    }
    return 0;
}
