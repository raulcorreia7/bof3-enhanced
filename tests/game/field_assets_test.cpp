#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/video.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/asset_source.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/sha256.h"
#include "games/bof3/emi.h"
#include "games/bof3/field/field_assets.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr auto kPath = std::string_view("BIN/WORLD00/AREA000.EMI");
constexpr std::size_t kSector = psx::kSectorSize;
constexpr std::uint32_t kProgram = 0x801F2C00;
constexpr std::uint32_t kProgramEntry = 4;
constexpr std::uint32_t kExit = 8;
constexpr std::uint32_t kDonor = kExit + bof3::kFieldExitBytes;
constexpr std::uint32_t kConditional = kDonor + bof3::kFieldExitBytes;
constexpr std::uint32_t kInvalidSpan = kConditional + bof3::kFieldExitBytes;
constexpr std::uint32_t kScript = 64;
constexpr std::size_t kActor = kScript + 3;
constexpr std::uint32_t kLoad = 96;

// One record of each section for an odd cell count tests both padding and table boundaries.
Bytes Map()
{
    Bytes result(161);
    result[0] = 3;
    result[1] = 3;
    result[2] = 24;
    result[4] = 31;
    result[6] = 32;
    result[8] = 34;
    result[0x14] = 21;
    result[0x2A] = 38;
    return result;
}

Bytes Scenes()
{
    return {3, 0, 0, 0, 1, 0, 1, 0, 7, 0, 1, 0, 2, 0, 2, 0, 9, 8, 2, 0, 3, 0, 3, 0, 11, 16, 3, 1};
}

void CopyTarget(Bytes& program, std::size_t to, std::size_t from)
{
    std::ranges::copy(std::span(program).subspan(from + 2, 6), program.data() + to + 2);
    program[to + 10] = program[from + 10];
}

Bytes Program()
{
    Bytes program(kLoad + 68);
    program[0] = 52;
    const Bytes exits{1, 0, 2, 0, 128, 1, 128,  0, 1, 2, 0x11, 0,   0, 2, 3,    0,
                      0, 1, 0, 2, 0,   3, 0x23, 0, 2, 2, 255,  255, 0, 0, 0,    0,
                      0, 1, 0, 0, 2,   0, 4,    0, 0, 1, 0,    1,   0, 2, 0x07, 0};
    std::ranges::copy(exits, program.data() + kExit);
    core::endian::WriteLe32(program.data() + kLoad + 0x20, kProgram + kExit);
    program[kLoad + 0x30] = 3;
    program[kScript] = 0xF0;
    program[kScript + 1] = 2;
    program[kScript + 2] = 0xFF;
    program[kActor + 2] = 1;
    program[kActor + 7] = 1;
    program[kActor + 9] = 2;
    program[kActor + 17] = 0xFE;
    program[kActor + 18] = 0xFF;
    core::endian::WriteLe32(program.data() + kLoad, kProgram + kScript);
    return program;
}

// The first section has two records and an alias back to the first.
// The second keeps an unusual step that reads an empty cell list.
Bytes Animations()
{
    return {
        8,  0, 0, 0, 36,   0,    0,  0,  6, 0, 26, 0, 6, 0, 2, 3, 5, 0, 3, 1, 0x80, 1, 4, 0,
        10, 0, 1, 5, 0xF8, 0xF0, 16, 32, 0, 0, 0,  0, 2, 0, 1, 2, 4, 0, 4, 1, 2,    0, 0, 0,
    };
}

Bytes Archive(const Bytes& animations = Bytes(12))
{
    const std::array entries = {Map(), Scenes(), Bytes(5000), Bytes(0x488), Program(), animations};
    constexpr std::array kAddresses = {0x80104000U, 0x800E3800U, 0x80032000U,
                                       0x800E4000U, kProgram,    0x800D3800U};
    Bytes archive(kSector);
    archive[0] = static_cast<std::uint8_t>(entries.size());
    std::ranges::copy(std::string_view("MATH_TBL"), archive.begin() + 8);
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const auto& bytes = entries[i];
        auto* const row = archive.data() + ((i + 1) * 16);
        core::endian::WriteLe32(row, static_cast<std::uint32_t>(bytes.size()));
        core::endian::WriteLe32(row + 4, kAddresses[i]);
        archive.insert(archive.end(), bytes.begin(), bytes.end());
        archive.resize(((archive.size() + kSector - 1) / kSector) * kSector);
    }
    return archive;
}

class Disc final : public psx::IDiscSource
{
public:
    Bytes archive = Archive();
    bool has_exe = true;

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (has_exe && path == "SLUS_004.22")
        {
            return psx::DiscFile{0, 2 * kSector};
        }
        if (path == kPath)
        {
            return psx::DiscFile{2, static_cast<std::uint32_t>(archive.size())};
        }
        return {};
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        std::array<std::uint8_t, kSector> sector{};
        if (lba == 0)
        {
            std::ranges::copy(std::string_view("PS-X EXE"), sector.begin());
            core::endian::WriteLe32(sector.data() + 0x18, 0x8017F800);
        }
        else if (lba == 1)
        {
            core::endian::WriteLe32(sector.data() + 0x174, kProgram + kLoad);
        }
        else
        {
            const auto start = (lba - 2) * kSector;
            if (start + kSector > archive.size())
            {
                return false;
            }
            std::ranges::copy(std::span(archive).subspan(start, kSector), sector.begin());
        }
        psx::ComposeSector(lba, sector, raw);
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "field"; }

    bool Valid(std::size_t index, const Bytes& replacement, std::string_view path = kPath)
    {
        runtime::CheckedAsset resolved;
        return bof3::ResolveFieldAsset(*this, path, index, archive, replacement, resolved);
    }
};

TEST_CASE("Field mounts permit cell and material edits but keep section offsets and bounds")
{
    Disc disc;
    auto map = Map();
    map[48] = 0x81;
    map[84] = 0xA7;
    map[96] = 1;
    map[121] = 1;
    map[122] = 7;
    map.back() = 0xFF;
    CHECK(disc.Valid(0, map));
    CHECK_FALSE(disc.Valid(0, map, "BIN/WORLD01/AREA000.EMI"));
    CHECK_FALSE(disc.Valid(0, map, "BIN/WORLD00/AREA00.EMI"));
    CHECK_FALSE(disc.Valid(0, map, "BIN/WORLD00/AREA0a0.EMI"));
    CHECK_FALSE(disc.Valid(5, Bytes(12)));
    CHECK_FALSE(disc.Valid(6, map));
    CHECK_FALSE(disc.Valid(0, Bytes(1)));
    for (auto at : {0U, 4U, 20U, 93U, 114U, 124U, 147U})
    {
        auto bad = map;
        bad[static_cast<std::size_t>(at)] ^= 1;
        CHECK_FALSE(disc.Valid(0, bad));
    }
    map[84] = 0x56;
    CHECK_FALSE(disc.Valid(0, map));
    map[84] = 0;
    map[96] = 2;
    CHECK_FALSE(disc.Valid(0, map));
    map[96] = 1;
    map[120] = 1;
    CHECK_FALSE(disc.Valid(0, map));
    map[121] = 8;
    CHECK_FALSE(disc.Valid(0, map));
    map[120] = 0;
    CHECK(disc.Valid(0, map));
    disc.archive[kSector + 2] = 0xFF;
    CHECK_FALSE(disc.Valid(0, map));
}

TEST_CASE("Area animations allow only the timing and pose of existing normal steps")
{
    Disc disc;
    const auto source = Animations();
    disc.archive = Archive(source);
    auto edit = source;
    edit.at(16) = 0;
    edit.at(17) = 1;
    edit.at(18) = 127;
    edit.at(40) = 10;
    CHECK(disc.Valid(5, edit));
    CHECK_FALSE(disc.Valid(5, edit, "BIN/WORLD01/AREA000.EMI"));

    for (std::size_t at = 0; at < edit.size(); ++at)
    {
        if (at == 16 || at == 17 || at == 18 || at == 19 || at == 40)
        {
            continue;
        }
        auto invalid = edit;
        invalid.at(at) ^= 1;
        CHECK_FALSE(disc.Valid(5, invalid));
    }
    edit.at(16) = 0x80;
    CHECK_FALSE(disc.Valid(5, edit));
    edit.at(16) = 1;
    edit.at(17) = 2;
    CHECK_FALSE(disc.Valid(5, edit));
    edit.pop_back();
    CHECK_FALSE(disc.Valid(5, edit));
}

TEST_CASE("Scaled actor cells share a single edge at either sign and mirror direction")
{
    constexpr std::int32_t kOne = 1 << 16;
    constexpr int kCell = 8;
    const auto rounded = [](int x, std::int32_t scale)
    {
        const double scaled = static_cast<double>(x) * scale / kOne;
        return static_cast<int>(scale >= 0 ? std::ceil(scaled) : std::floor(scaled));
    };
    for (const int step : {0, 1, 7, 15, 16, 17, 30, 31, 47, 64})
    {
        for (const int sign : {-1, 1})
        {
            const int scale = sign * step * (kOne / 16);
            for (int origin = -128; origin <= 127; ++origin)
            {
                const auto at = static_cast<std::int16_t>(origin);
                const psx::SpriteCell cell{.x = at, .y = at, .w = kCell, .h = kCell};
                const auto span = rounded(origin, scale) + rounded(kCell, scale);
                const auto joined = rounded(origin + kCell, scale);
                const auto normal = bof3::SharedSpriteEdges(cell, scale, scale, false);
                const auto mirrored = bof3::SharedSpriteEdges(cell, scale, scale, true);
                CHECK(span + normal.right == joined);
                CHECK(span + normal.bottom == joined);
                CHECK(-span + mirrored.left == -joined);
                CHECK(mirrored.bottom == normal.bottom);
                CHECK(normal.left == 0);
                CHECK(mirrored.right == 0);
            }
        }
    }
}

TEST_CASE("A wide pose borrows only missing animation cells from the mounted section")
{
    // One cropped pose and a complete pose with shared bottom rows. Signed
    // displacements from the joint can exceed a byte, unlike each input offset.
    constexpr std::uint16_t kOpen = 20;
    constexpr std::uint16_t kFolded = 47;
    const Bytes scripts = {8,  0,   0,   0,   63,  0,  0,  0,   6,   0,   6, 0,  18, 0,   1,  1,
                           1,  0,   2,   0,   1,   5,  28, 10,  160, 216, 6, 1,  1,  0,   12, 0,
                           13, 0,   14,  0,   15,  0,  16, 0,   17,  0,   0, 0,  0,  0,   0,  3,
                           4,  146, 238, 152, 200, 13, 28, 250, 160, 200, 5, 28, 10, 160, 216};
    const psx::SpriteCell parent{.u = 160, .v = 216, .w = 16, .h = 16};
    std::array<psx::SpriteCell, 2> cells{};
    constexpr bof3::SpriteGroup groups[] = {{{160, 216, 5}, {152, 200, 4}}};
    const bof3::SpriteCompletion rule{bof3::SpriteBank::Field, 0, 2, 5, groups};
    CHECK(scripts.size() == scripts[4]);
    CHECK(bof3::CompleteSpritePose(rule, scripts, kOpen, parent, cells) == 2);
    CHECK(cells[0].x == 0);
    CHECK(cells[0].y == -16);
    CHECK(cells[0].h == 16);
    CHECK(cells[1].x == -138);
    CHECK(cells[1].w == 8);
    CHECK(bof3::CompleteSpritePose(rule, scripts, kFolded, parent, cells) == 0);
    CHECK(bof3::CompleteSpritePose(rule, scripts, kOpen, parent, std::span(cells).first<1>()) == 0);
    CHECK(bof3::CompleteSpritePose(rule, scripts, kOpen, {}, cells) == 0);
    CHECK(bof3::CompleteSpritePose(rule, std::span(scripts).first(kFolded), kOpen, parent, cells) ==
          0);
    auto malformed = scripts;
    malformed[kFolded] = 4;
    CHECK(bof3::CompleteSpritePose(rule, malformed, kOpen, parent, cells) == 0);

    // A staged battle record contains two poses and no field directory.
    constexpr std::uint16_t kBattleOpen = 6;
    const Bytes staged = {2,   0,   4,   0,   10, 0,  1,   5,   28,  10, 160, 216, 3,   4,
                          146, 238, 152, 200, 13, 28, 250, 160, 200, 5,  28,  10,  160, 216};
    const bof3::SpriteCompletion battle{.bank = bof3::SpriteBank::Battle,
                                        .pose = 1,
                                        .groups = groups,
                                        .slot_bytes = static_cast<std::uint16_t>(staged.size())};
    CHECK(bof3::CompleteSpritePose(battle, staged, kBattleOpen, parent, cells) == 2);
    CHECK(cells[1].x == -138);
    CHECK(bof3::CompleteSpritePose(battle, std::span(staged).first(kBattleOpen), kBattleOpen,
                                   parent, cells) == 0);

    auto pack = rule;
    pack.donor_override = std::span(scripts).subspan(kFolded);
    CHECK(bof3::CompleteSpritePose(pack, malformed, kOpen, parent, cells) == 2);
    pack.donor_override = pack.donor_override.first<1>();
    CHECK(bof3::CompleteSpritePose(pack, scripts, kOpen, parent, cells) == 0);

    // A native outer strip in the folded stance leaves only the new tip to draw.
    constexpr psx::SpriteCell tip[] = {{-138, -28, 152, 200, 8, 16}, {-139, -14, 152, 214, 1, 2}};
    const bof3::SpriteContour edge[] = {{groups[0].parent, tip}};
    const bof3::SpriteCompletion outline{.contours = edge};
    CHECK(bof3::CompleteSpritePose(outline, scripts, kOpen, parent, cells) == 2);
    CHECK(bof3::CompleteSpritePose(outline, scripts, kFolded, parent, cells) == 1);
    CHECK(cells[0].x == -139);
    CHECK(bof3::CompleteSpritePose(outline, malformed, kFolded, parent, cells) == 0);
    CHECK(bof3::CompleteSpritePose(outline, scripts, kOpen, parent, std::span(cells).first<1>()) ==
          0);
    const bof3::SpriteContour alternate[] = {{groups[0].parent, tip, groups[0].first},
                                             {groups[0].first, std::span(tip).last<1>()}};
    const bof3::SpriteCompletion selected{.contours = alternate};
    CHECK(bof3::CompleteSpritePose(selected, scripts, kFolded, parent, cells) == 1);
    CHECK(cells[0].x == tip[1].x - 138);
    CHECK(cells[0].y == tip[1].y - 28);
}

TEST_CASE("Malformed area script layouts cannot grant a step edit")
{
    for (const auto at : {0U, 4U, 8U, 10U, 12U, 14U, 15U, 22U, 24U, 26U, 36U})
    {
        auto source = Animations();
        source.at(static_cast<std::size_t>(at)) = 0xFF;
        auto edit = source;
        edit.at(16) = 3;
        CHECK_FALSE(bof3::ValidateFieldAnimations(source, edit));
    }
    auto oversized = Animations();
    oversized.resize(65537);
    CHECK_FALSE(bof3::ValidateFieldAnimations(oversized, oversized));
}

TEST_CASE("An invalid area animation rejects the complete field pack")
{
    runtime::Game game;
    game.resolve_asset = &bof3::ResolveEmiAssetAbi;
    game.validate_asset = &bof3::ValidateEmiAssetAbi;
    game.resolve_checked_asset = &bof3::ResolveFieldAssetAbi;
    auto setup = Program();
    const auto hash = core::hash::Sha256::Hex(setup);
    CopyTarget(setup, kExit, kDonor);
    const auto original = Animations();
    auto source = std::make_unique<Disc>();
    source->archive = Archive(original);
    std::unique_ptr<psx::IDiscSource> disc = std::move(source);
    std::array entries = {
        runtime::AssetReplacement{std::string(kPath), kProgramEntry, hash, setup},
        runtime::AssetReplacement{std::string(kPath), 5, core::hash::Sha256::Hex(original),
                                  original},
    };
    std::string fingerprint;
    std::string error;
    entries[1].bytes[17] = 2;
    CHECK_FALSE(runtime::MountAssets(game, disc, entries, fingerprint, error));
    CHECK(disc->NativeAssets().empty());
    entries[1].bytes[17] = 1;
    CHECK(runtime::MountAssets(game, disc, entries, fingerprint, error));
}

TEST_CASE("Scene material changes keep palette selectors local and preserve script bindings")
{
    Disc disc;
    auto scenes = Scenes();
    scenes[6] = 2;
    scenes[8] = 13;
    scenes[9] = 8;
    scenes[10] = 4;
    CHECK(disc.Valid(1, scenes));
    for (auto at : {0U, 4U, 6U, 8U, 9U, 10U, 11U})
    {
        auto invalid = scenes;
        invalid[static_cast<std::size_t>(at)] = 0xFF;
        CHECK_FALSE(disc.Valid(1, invalid));
    }
}

TEST_CASE("Battle grid padding and enemy record storage are immutable")
{
    Disc disc;
    Bytes grid(5000);
    grid[4] = 0xF0;
    CHECK(disc.Valid(2, grid));
    grid[4] |= 1;
    CHECK_FALSE(disc.Valid(2, grid));
    grid[4] = 0;
    grid[5] = 1;
    CHECK_FALSE(disc.Valid(2, grid));

    Bytes encounters(0x488);
    encounters[0] = 7;
    encounters[1] = 0xFF;
    encounters[71] = 250;
    CHECK(disc.Valid(3, encounters));
    encounters[0] = 8;
    CHECK_FALSE(disc.Valid(3, encounters));
    encounters[0] = 0;
    encounters[72] = 1;
    CHECK_FALSE(disc.Valid(3, encounters));
}

TEST_CASE("Area setup edits never change control flow, pointers or executable bytes")
{
    Disc disc;
    auto setup = Program();
    setup[kActor] = 7;
    setup[kActor + 2] = 2;
    setup[kActor + 6] = 1;
    setup[kActor + 7] = 2;
    CHECK_FALSE(disc.Valid(kProgramEntry, setup));
    setup[kActor + 7] = 1;
    CHECK(disc.Valid(kProgramEntry, setup));
    for (auto at :
         {0U, 4U, kScript, kScript + 1U, kScript + 2U, kScript + 3U, kScript + 4U, kScript + 6U,
          kScript + 9U, kScript + 10U, kScript + 11U, kScript + 12U, kScript + 20U, kScript + 21U,
          kScript + 22U, kLoad, kLoad + 0x20, kLoad + 0x30, kLoad + 67U})
    {
        auto invalid = setup;
        invalid[at] ^= 0xFF;
        CHECK_FALSE(disc.Valid(kProgramEntry, invalid));
    }
    setup[kActor + 2] = 3;
    CHECK_FALSE(disc.Valid(kProgramEntry, setup));
    setup = Program();
    setup[kActor] = 8;
    CHECK_FALSE(disc.Valid(kProgramEntry, setup));
    setup[kActor] = 1;
    setup[kActor + 7] = 3;
    CHECK_FALSE(disc.Valid(kProgramEntry, setup));
    disc.has_exe = false;
    CHECK_FALSE(disc.Valid(kProgramEntry, Program()));
    CHECK(disc.Valid(0, Map()));
}

TEST_CASE("Scripted battle entries keep field actor slots and half-cell positions")
{
    Disc disc;
    auto setup = Program();
    constexpr std::uint8_t kBattleActor = 7U << 4;
    constexpr std::size_t kSlot = 3;
    setup[kActor] = kBattleActor;
    setup[kActor + 1] = 1;
    setup[kActor + 2] = 152;
    setup[kActor + 5] = 5;
    setup[kActor + 6] = 25;
    setup[kActor + 7] = 0;
    setup[kActor + 8] = 58;
    setup[kActor + 16] = kSlot;
    const auto entries = bof3::FieldBattleEntries(disc, 0, setup);
    CHECK(entries[0].scene == 0);
    CHECK(entries[kSlot].scene == 408);
    CHECK(entries[kSlot].half_x == 51);
    CHECK(entries[kSlot].half_y == 116);
    setup[kActor + 16] = static_cast<std::uint8_t>(entries.size());
    CHECK(bof3::FieldBattleEntries(disc, 0, setup)[kSlot].scene == 0);

    // An incomplete following actor rejects the entire stream.
    setup[kActor + 16] = kSlot;
    setup[kActor + 17] = kBattleActor;
    CHECK(bof3::FieldBattleEntries(disc, 0, setup)[kSlot].scene == 0);
}

TEST_CASE("A field exit can only reuse a whole retail destination from this source area")
{
    Disc disc;
    auto edit = Program();
    CopyTarget(edit, kExit, kDonor);
    CHECK(disc.Valid(kProgramEntry, edit));
    edit.at(kActor + 7) = 2;
    CHECK(disc.Valid(kProgramEntry, edit));
    for (std::size_t byte = 0; byte < bof3::kFieldExitBytes; ++byte)
    {
        auto invalid = edit;
        invalid[kExit + byte] ^= 1;
        CHECK_FALSE(disc.Valid(kProgramEntry, invalid));
    }
    for (auto row : {kConditional, kInvalidSpan})
    {
        auto invalid = Program();
        CopyTarget(invalid, row, kDonor);
        CHECK_FALSE(disc.Valid(kProgramEntry, invalid));
        invalid = Program();
        CopyTarget(invalid, kExit, row);
        CHECK_FALSE(disc.Valid(kProgramEntry, invalid));
    }
    auto forged = edit;
    forged[kDonor + 4] ^= 0x80;
    CopyTarget(forged, kExit, kDonor);
    CHECK_FALSE(disc.Valid(kProgramEntry, forged));
    auto reverse = Program();
    CopyTarget(reverse, kDonor, kExit);
    CHECK(disc.Valid(kProgramEntry, reverse));
}

TEST_CASE("Null, overlapping and out-of-range exit tables leave actor editing available")
{
    for (std::uint32_t address :
         {0U, kProgram + 2U, kProgram + 20U, kProgram + kScript, kProgram + 2000U})
    {
        auto before = Program();
        core::endian::WriteLe32(before.data() + kLoad + 0x20, address);
        auto edit = before;
        edit.at(kActor) = 5;
        Disc disc;
        runtime::CheckedAsset resolved;
        const auto valid = [&]()
        { return bof3::ResolveFieldSetup(disc, 0, {3, 3, {}}, before, edit, resolved); };
        CHECK(valid());
        CopyTarget(edit, kExit, kDonor);
        CHECK_FALSE(valid());
    }
}

TEST_CASE("The mounted native view carries only hash-checked setup and exit data")
{
    runtime::Game game;
    game.resolve_asset = &bof3::ResolveEmiAssetAbi;
    game.validate_asset = &bof3::ValidateEmiAssetAbi;
    game.resolve_checked_asset = &bof3::ResolveFieldAssetAbi;
    std::unique_ptr<psx::IDiscSource> disc = std::make_unique<Disc>();
    auto setup = Program();
    const auto hash = core::hash::Sha256::Hex(setup);
    CopyTarget(setup, kExit, kDonor);
    setup[kActor + 7] = 2;
    std::array entries = {runtime::AssetReplacement{std::string(kPath), kProgramEntry, "", setup}};
    std::string fingerprint;
    std::string error;
    CHECK_FALSE(runtime::MountAssets(game, disc, entries, fingerprint, error));
    CHECK(disc->NativeAssets().empty());
    entries[0].sha256 = hash;
    CHECK(runtime::MountAssets(game, disc, entries, fingerprint, error));
    entries[0].bytes.clear();
    disc = runtime::WrapDiscWithEmiOverrides(std::move(disc), game,
                                             std::make_shared<runtime::AssetSource>(), false);
    const auto assets = disc->NativeAssets();
    CHECK(assets.size() == 2);
    if (assets.size() != 2)
    {
        return;
    }
    CHECK(assets[0].key == bof3::kFieldAreas);
    CHECK(std::ranges::equal(assets[0].bytes,
                             std::span(setup).subspan(kExit, bof3::kFieldExitBytes * 4)));
    CHECK(assets[1].key == 0);
    CHECK(std::ranges::equal(assets[1].bytes, std::span(setup).subspan(kScript, 22)));
}

TEST_CASE("Contour completion suppresses only sides covered by active sprite extensions")
{
    static constexpr psx::SpriteCell kFrontCell{.x = -4, .y = 2, .u = 0, .v = 0, .w = 4, .h = 4};
    static constexpr psx::SpriteCell kBackCell{.x = 6, .y = -3, .u = 8, .v = 0, .w = 4, .h = 4};
    static constexpr std::array<psx::SpriteCell, 1> kFrontCells{kFrontCell};
    static constexpr std::array<psx::SpriteCell, 1> kBackCells{kBackCell};
    static constexpr std::array<bof3::SpriteContour, 2> kContours{{
        {.parent = {.u = 160, .v = 0, .size = 7}, .cells = kFrontCells, .side = 1U},
        {.parent = {.u = 168, .v = 64, .size = 11}, .cells = kBackCells, .side = 2U},
    }};
    std::vector<std::uint8_t> scripts(64, 0U);
    core::endian::WriteLe32(scripts.data(), 8U);
    core::endian::WriteLe32(scripts.data() + 4U, 32U);
    scripts[8] = 2U;
    scripts[9] = 7U;
    scripts[10] = 10;
    scripts[11] = 20;
    scripts[12] = 160;
    scripts[13] = 0;
    scripts[14] = 11U;
    scripts[15] = 12;
    scripts[16] = 22;
    scripts[17] = 168;
    scripts[18] = 64;
    const bof3::SpriteCompletion rule{.bank = bof3::SpriteBank::Field, .contours = kContours};
    const psx::SpriteCell parent{.u = 160, .v = 0, .w = 32, .h = 16};
    std::array<psx::SpriteCell, 8> out{};
    CHECK(bof3::CompleteSpritePose(rule, scripts, 8U, parent, out, 0U) == 2U);
    CHECK(bof3::CompleteSpritePose(rule, scripts, 8U, parent, out, 1U) == 1U);
    CHECK(out[0].u == 8U);
    CHECK(bof3::CompleteSpritePose(rule, scripts, 8U, parent, out, 2U) == 1U);
    CHECK(out[0].u == 0U);
    CHECK(bof3::CompleteSpritePose(rule, scripts, 8U, parent, out, 3U) == 0U);
}
} // namespace
