#include "../test_util.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/math/endian.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace psx::test
{
namespace
{

namespace fs = std::filesystem;

constexpr std::uint32_t kCnfLba = 20;
constexpr std::uint32_t kExeLba = 21;
constexpr std::uint32_t kStreamLba = 30;
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kRootLba = 18;
constexpr std::size_t kRootRecordOffset = 156;
constexpr std::uint8_t kStreamFill = 0x5A;
const std::string kCnf = "BOOT = cdrom:\\SLUS_004.22;1\n";

fs::path TempFolder(const char* name)
{
    const fs::path folder = test_util::MakeTempDir(name);
    fs::create_directories(folder / "BIN");
    return folder;
}

void WriteFile(const fs::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::uint8_t> ExeBytes()
{
    std::vector<std::uint8_t> data(kSectorSize + 100);
    for (std::size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<std::uint8_t>(i);
    }
    return data;
}

std::vector<std::uint8_t> Bytes(const std::string& text)
{
    return {text.begin(), text.end()};
}

void WriteTree(const fs::path& root, bool upper)
{
    const std::vector<std::uint8_t> stream(std::size_t{2U} * kXaSectorSize, kStreamFill);
    WriteFile(root / (upper ? "SYSTEM.CNF" : "system.cnf;1"), Bytes(kCnf));
    WriteFile(root / (upper ? "SLUS_004.22" : "slus_004.22;1"), ExeBytes());
    WriteFile(root / "BIN" / (upper ? "A.STR" : "a.str;1"), stream);
}

void CheckTree(bool upper)
{
    const fs::path root = TempFolder(upper ? "bof3-tree-upper" : "bof3-tree-lower");
    WriteTree(root, upper);
    const std::array candidates = {root / "missing", root};
    auto disc = LocateDisc(candidates, "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        fs::remove_all(root);
        return;
    }

    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);

    const auto exe = disc->Find("\\slus_004.22;1");
    CHECK((exe && exe->lba == kExeLba && exe->size == ExeBytes().size()));
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    const auto stream = disc->Find("BIN/A.STR");
    CHECK((stream && stream->lba == kStreamLba && stream->size == 2 * kSectorSize));

    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, kRawSectorSize> expected{};
    const auto executable = ExeBytes();
    constexpr std::array<std::uint32_t, 4> kReadOrder{1U, 0U, 1U, 1U};
    for (const auto sector : kReadOrder)
    {
        const auto offset = static_cast<std::size_t>(sector) * kSectorSize;
        const auto count = std::min<std::size_t>(kSectorSize, executable.size() - offset);
        const auto lba = kExeLba + sector;
        ComposeSector(lba, std::span(executable).subspan(offset, count), expected.data());
        CHECK((disc->ReadSector(lba, raw.data()) && raw == expected));
    }
    CHECK(disc->ReadSector(kStreamLba + 1, raw.data()));
    CHECK((raw[15] == 2 && raw[16] == kStreamFill && raw[16 + kXaSectorSize - 1] == kStreamFill));
    CHECK((raw[12] == 0x00 && raw[13] == 0x02 && raw[14] == 0x31));
    CHECK(!disc->ReadSector(kStreamLba - 5, raw.data()));
    disc.reset();
    fs::remove_all(root);
}

void CheckTruncatedTree()
{
    const fs::path root = TempFolder("bof3-tree-truncated");
    WriteTree(root, true);
    auto disc = OpenExtractedTree(root, "SLUS_004.22");
    CHECK(disc != nullptr);
    if (disc)
    {
        const std::array<std::uint32_t, 3> slots = {kStreamLba, kCnfLba, kExeLba};
        disc->BindSlotLbas(slots);
        // Shorten both files after the snapshot, before the first read.
        fs::resize_file(root / "SLUS_004.22", kSectorSize + 50U);
        fs::resize_file(root / "BIN" / "A.STR", (2U * kXaSectorSize) - 1U);
        std::array<std::uint8_t, kRawSectorSize> raw{};
        CHECK(disc->ReadSector(kExeLba, raw.data()));
        CHECK(!disc->ReadSector(kExeLba + 1U, raw.data()));
        CHECK(!disc->ReadFile("SLUS_004.22"));
        CHECK(disc->ReadSector(kStreamLba, raw.data()));
        CHECK(disc->SectorView(kStreamLba + 1U, raw).empty());
    }
    disc.reset();
    fs::remove_all(root);
}

void CheckDuplicatePaths()
{
    for (const auto* alias : {"system.cnf;1", "slus_004.22;1", "BIN/ETC/start.emi;1"})
    {
        const fs::path root = TempFolder("bof3-tree-duplicates");
        WriteTree(root, true);
        fs::create_directory(root / "BIN" / "ETC");
        WriteFile(root / "BIN/ETC/START.EMI", Bytes("original"));
        WriteFile(root / "README.TXT", Bytes("notes"));
        WriteFile(root / "readme.txt;1", Bytes("more notes"));
        const std::array candidates = {root};
        {
            auto disc = LocateDisc(candidates, "SLUS_004.22");
            CHECK((disc && disc->ReadFile("BIN/ETC/START.EMI") == Bytes("original")));
        }
        WriteFile(root / alias, Bytes("ambiguous"));
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));
        fs::remove_all(root);
    }
}

void CheckOversizedTreeFile()
{
#ifndef _WIN32
    // Use a sparse file so only the length crosses the 32-bit boundary.
    const fs::path root = TempFolder("bof3-tree-oversized");
    WriteTree(root, true);
    constexpr std::uintmax_t kMaxSize = std::numeric_limits<std::uint32_t>::max();
    WriteFile(root / "NOTES", Bytes("x"));
    fs::resize_file(root / "NOTES", kMaxSize + 2U);
    {
        auto disc = OpenExtractedTree(root, "SLUS_004.22");
        CHECK((disc && !disc->Find("NOTES") && disc->ReadFile("SLUS_004.22") == ExeBytes()));
    }
    fs::resize_file(root / "SLUS_004.22", kMaxSize + 2U);
    CHECK(!OpenExtractedTree(root, "SLUS_004.22"));
    fs::remove_all(root);
#endif
}

void CheckDataFolder()
{
    const fs::path root = TempFolder("bof3-data");
    const auto bin = root / "BIN";
    fs::create_directory(bin / "ETC");
    const auto path = bin / "ETC/START.EMI";
    std::ofstream(path) << "abc";
    std::ofstream(bin / "ETC/AAA.EMI") << "ignored";
    constexpr std::array kEntries = {
        DiscCatalogEntry{"BIN/ETC/START.EMI", kStreamLba, 3U,
                         "a9993e364706816aba3e25717850c26c9cd0d89d", false},
        DiscCatalogEntry{"SLUS_004.22", kStreamLba + 1U, kSectorSize, "", false}};
    const DiscCatalog catalog{"SLUS-00422", kEntries};
    for (const auto& folder : {root, bin})
    {
        auto disc = LocateDisc(std::array{folder}, "SLUS_004.22", catalog);
        CHECK(disc != nullptr);
        if (disc)
        {
            CHECK(VerifyDisc(*disc, catalog.serial, "SLUS_004.22").ok);
            CHECK(!VerifyDisc(*disc, "SLPS-00990", "SLUS_004.22").ok);
            CHECK(disc->Find(kEntries[0].path).value_or(DiscFile{}).lba == kStreamLba);
            CHECK(!disc->ReadFile(kEntries[1].path));
            CHECK(disc->TimingExtent(kEntries[1].path).has_value());
        }
    }
    std::ofstream(path) << "bad";
    CHECK(!LocateDisc(std::array{bin}, "SLUS_004.22", catalog));
    fs::remove(path);
    CHECK(!LocateDisc(std::array{root}, "SLUS_004.22", catalog));
    fs::remove_all(root);
}

void CheckBinDirectory()
{
    const fs::path root = test_util::MakeTempDir("bof3-bin");
    const fs::path bin = root / "bIn";
    fs::create_directory(bin);
    WriteFile(bin / "A.STR", Bytes("stream"));
    const std::array candidates = {bin};
    CHECK(!LocateDisc(candidates, "SLUS_004.22"));
    WriteFile(root / "system.cnf;1", Bytes(kCnf));
    CHECK(!LocateDisc(candidates, "SLUS_004.22"));
    WriteFile(root / "slus_004.22;1", ExeBytes());
    CHECK(!LocateDisc(candidates, "SLPS_009.90"));
    const std::array fallback = {root};
    CHECK(!LocateDisc(root / "missing", fallback, "SLUS_004.22"));
    CHECK(!LocateDisc({}, candidates, "SLUS_004.22"));
    CHECK(LocateDisc({}, fallback, "SLUS_004.22") != nullptr);
    CHECK(LocateDisc(bin, fallback, "SLUS_004.22") != nullptr);
    for (const auto& path : {bin, bin / ""})
    {
        auto disc = LocateDisc(std::array{path}, "SLUS_004.22");
        CHECK(disc != nullptr);
        if (disc)
        {
            CHECK(VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok);
            CHECK(!VerifyDisc(*disc, "SLPS-00990", "SLUS_004.22").ok);
            CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
            CHECK(disc->ReadFile("BIN/A.STR") == Bytes("stream"));
        }
    }
    for (const auto& other : {root / "LOGO", root / "BIN;1", bin / "DATA"})
    {
        fs::create_directory(other);
        CHECK(!LocateDisc(std::array{other}, "SLUS_004.22"));
        CHECK(!LocateDisc(other, fallback, "SLUS_004.22"));
    }
    // A folder named BIN can itself be a root. Its missing BIN child is not a selection.
    WriteFile(bin / "SYSTEM.CNF", Bytes(kCnf));
    WriteFile(bin / "SLUS_004.22", Bytes("inner"));
    CHECK(!LocateDisc(std::array{bin / "BIN"}, "SLUS_004.22"));
    {
        auto disc = LocateDisc(candidates, "SLUS_004.22");
        CHECK((disc && disc->ReadFile("SLUS_004.22") == Bytes("inner")));
    }
    fs::remove_all(root);
}

template <std::size_t N> auto Record(const char (&name)[N], std::uint32_t lba, std::uint32_t size)
{
    constexpr std::size_t kNameOffset = 33;
    constexpr std::size_t kLength = N - 1U;
    constexpr std::size_t kRecordSize = kNameOffset + kLength + (kLength % 2U == 0U ? 1U : 0U);
    static_assert(kRecordSize <= std::numeric_limits<std::uint8_t>::max());
    std::array<std::uint8_t, kRecordSize> record{};
    record[0] = static_cast<std::uint8_t>(record.size());
    std::memcpy(&record[2], &lba, sizeof(lba));
    std::memcpy(&record[10], &size, sizeof(size));
    record[32] = static_cast<std::uint8_t>(kLength);
    std::memcpy(&record[kNameOffset], name, kLength);
    return record;
}

std::vector<std::uint8_t> IsoTrack()
{
    const std::uint32_t sectors = kExeLba + 1;
    std::vector<std::uint8_t> track(static_cast<std::size_t>(sectors) * kRawSectorSize);
    std::vector<std::vector<std::uint8_t>> payloads(sectors,
                                                    std::vector<std::uint8_t>(kSectorSize));

    constexpr std::array<std::uint8_t, 7> kDescriptor = {1, 'C', 'D', '0', '0', '1', 1};
    std::ranges::copy(kDescriptor, payloads[kVolumeDescriptorLba].begin());
    const auto root = Record("\0", kRootLba, kSectorSize);
    std::memcpy(&payloads[kVolumeDescriptorLba][kRootRecordOffset], root.data(), root.size());
    const auto cnf = Record("SYSTEM.CNF;1", kCnfLba, static_cast<std::uint32_t>(kCnf.size()));
    std::memcpy(payloads[kRootLba].data(), cnf.data(), cnf.size());
    std::memcpy(payloads[kCnfLba].data(), kCnf.data(), kCnf.size());
    const auto exe = Record("SLUS_004.22;1", kExeLba, 1U);
    std::memcpy(payloads[kRootLba].data() + cnf.size(), exe.data(), exe.size());
    payloads[kExeLba][0] = kStreamFill;

    for (std::uint32_t lba = 0; lba < sectors; ++lba)
    {
        ComposeSector(lba, payloads[lba], &track[static_cast<std::size_t>(lba) * kRawSectorSize]);
    }
    return track;
}

void CheckDiscImages()
{
    const fs::path folder = TempFolder("bof3-cue");
    const fs::path bin = folder / "game.BiN";
    const fs::path cue = folder / "game.CuE";
    WriteFile(bin, IsoTrack());
    CHECK(!LocateDisc(std::array{folder}, "SLUS_004.22"));
    {
        auto image = LocateDisc(bin, {}, "SLUS_004.22");
        CHECK((image && image->Cue() == bin && image->TotalSectors() == kExeLba + 1U));
        if (image)
        {
            CHECK(VerifyDisc(*image, "SLUS-00422", "SLUS_004.22").ok);
            CHECK(!VerifyDisc(*image, "SLPS-00990", "SLUS_004.22").ok);
            CHECK(!VerifyDisc(*image, "SLUS-00422", "MISSING").ok);
            CHECK(image->ReadFile("SLUS_004.22") == std::vector<std::uint8_t>{kStreamFill});
            std::array<std::uint8_t, kRawSectorSize> raw{};
            CHECK(!image->ReadSector(image->TotalSectors(), raw.data()));
        }
    }
    std::ofstream(cue) << "FILE \"game.BiN\" BINARY\n  TRACK 01 MODE2/2352\n";

    CHECK(!LocateDisc(std::array{folder / "BIN"}, "SLUS_004.22"));
    CHECK(LocateDisc(std::array{cue}, "SLUS_004.22") != nullptr);
    const std::array candidates = {folder};
    auto disc = LocateDisc(candidates, "SLUS_004.22");
    CHECK((disc != nullptr && disc->Cue() == cue));
    if (!disc)
    {
        fs::remove_all(folder);
        return;
    }
    CHECK(disc->ReadFile("system.cnf") == Bytes(kCnf));
    CHECK(!disc->Find("BIN/A.STR"));

    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    for (std::uint32_t lba = 0U; lba < disc->TotalSectors(); ++lba)
    {
        CHECK(disc->ReadSector(lba, raw.data()));
        const std::span<const std::uint8_t> view = disc->SectorView(lba, scratch);
        CHECK(view.size() == kRawSectorSize);
        CHECK(view.data() != scratch.data());
        CHECK(std::equal(view.begin(), view.end(), raw.begin()));
    }

    disc.reset();
    std::ofstream(folder / "other.cue") << "FILE \"game.BiN\" BINARY\n";
    CHECK(!LocateDisc(candidates, "SLUS_004.22"));
    fs::remove_all(folder);
}

void CheckMixedFolder()
{
    const auto root = TempFolder("mixed-disc");
    const auto cue = root / "game.cue";
    const auto bin = root / "game.bin";
    const auto exe = root / "SLUS_004.22";
    WriteFile(bin, IsoTrack());
    std::ofstream(cue) << "FILE \"game.bin\" BINARY\n  TRACK 01 MODE2/2352\n";
    WriteFile(exe, Bytes("abc"));
    const std::array entries = {
        DiscCatalogEntry{"SYSTEM.CNF", kCnfLba, static_cast<std::uint32_t>(kCnf.size()), "", false},
        DiscCatalogEntry{"SLUS_004.22", kExeLba, 3U, "a9993e364706816aba3e25717850c26c9cd0d89d",
                         false}};
    const DiscCatalog catalog{"SLUS-00422", entries};
    const auto open = [&](const fs::path& path)
    { return LocateDisc(path, {}, "SLUS_004.22", catalog); };
    {
        auto disc = open(root);
        CHECK((disc && disc->Cue() == root && disc->TotalSectors() == kExeLba + 1U));
        if (disc)
        {
            CHECK(disc->ReadFile("\\slus_004.22;1") == Bytes("abc"));
            CHECK(disc->ReadFile("/system.cnf;1") == Bytes(kCnf));
            CHECK(!disc->Find("BIN/MISSING.EMI"));
            std::array<std::uint8_t, kRawSectorSize> raw{};
            CHECK((disc->ReadSector(kCnfLba, raw.data()) && raw[kSectorDataOffset] == 'B'));
            const auto view = disc->SectorView(kExeLba, raw);
            CHECK((view.size() == raw.size() && view[kSectorDataOffset + 2U] == 'c' &&
                   view[kSectorDataOffset + 3U] == 0U));
        }
        for (const auto& image : {cue, bin})
        {
            auto direct = open(image);
            CHECK((direct &&
                   direct->ReadFile("SLUS_004.22") == std::vector<std::uint8_t>{kStreamFill}));
        }
    }
    WriteFile(exe, Bytes("bad"));
    CHECK(!open(root));
    WriteFile(root / "SYSTEM.CNF", Bytes(kCnf));
    std::ofstream(cue) << "stale";
    auto complete = open(root);
    CHECK(
        (complete && complete->Cue().empty() && complete->ReadFile("SLUS_004.22") == Bytes("bad")));
    complete.reset();
    fs::remove_all(root);
}

constexpr auto kLocal = kExeLba + 1U;
constexpr auto kRemote = kLocal + 2U;
constexpr std::size_t kDirectoryOffset =
    (std::size_t{kRootLba} * kRawSectorSize) + kSectorDataOffset;

std::vector<std::uint8_t> StreamTrack()
{
    auto track = IsoTrack();
    track.resize((std::size_t{kRemote} + 1U) * kRawSectorSize);
    const auto record = Record("REMOTE.STR;1", kRemote, kSectorSize);
    auto* directory = track.data() + kDirectoryOffset;
    directory += directory[0];
    directory += directory[0];
    std::ranges::copy(record, directory);
    std::array<std::uint8_t, kXaSectorSize> payload{};
    payload.fill(kStreamFill);
    for (auto lba = kLocal; lba <= kRemote; ++lba)
    {
        ComposeSector(lba, payload, track.data() + (std::size_t{lba} * kRawSectorSize));
    }
    return track;
}

void CheckMixedStreams()
{
    const auto root = TempFolder("mixed-streams");
    const auto stream = root / "LOCAL.STR";
    const auto cue = root / "disc.cue";
    const auto bin = root / "disc.bin";
    WriteFile(bin, StreamTrack());
    std::ofstream(cue) << "FILE \"disc.bin\" BINARY\n  TRACK 01 MODE2/2352\n";
    WriteFile(root / "SYSTEM.CNF", Bytes(kCnf));
    WriteFile(root / "SLUS_004.22", Bytes("x"));
    WriteFile(stream, std::vector<std::uint8_t>(kXaSectorSize, 1U));
    const std::array entries = {
        DiscCatalogEntry{"SYSTEM.CNF", kCnfLba, static_cast<std::uint32_t>(kCnf.size()), "", false},
        DiscCatalogEntry{"SLUS_004.22", kExeLba, 1U, "", false},
        DiscCatalogEntry{"LOCAL.STR", kLocal, 2U * kXaSectorSize, "", true},
        DiscCatalogEntry{"REMOTE.STR", kRemote, kXaSectorSize, "", true}};
    const auto open = [&] { return LocateDisc(root, {}, "SLUS_004.22", {"SLUS-00422", entries}); };
    {
        auto disc = open();
        CHECK((disc && disc->Cue() == root));
        if (disc)
        {
            for (const auto& [path, fill] :
                 {std::pair{"local.str;1", 1U},
                  std::pair{"REMOTE.STR", static_cast<unsigned>(kStreamFill)}})
            {
                const auto file = disc->Find(path);
                const auto timing = disc->TimingExtent(path);
                CHECK((file && timing && file->size == kSectorSize && file->size == timing->size &&
                       file->lba == timing->lba));
                CHECK(disc->ReadFile(path) ==
                      std::vector<std::uint8_t>(kSectorSize, static_cast<std::uint8_t>(fill)));
            }
            std::array<std::uint8_t, kRawSectorSize> raw{};
            CHECK(!disc->ReadSector(kLocal + 1U, raw.data()));
            CHECK((disc->ReadSector(kRemote, raw.data()) && raw[kSectorDataOffset] == kStreamFill));
        }
    }
    fs::resize_file(stream, kXaSectorSize - 1U);
    CHECK(!open());
    fs::remove_all(root);
}

void WriteAt(std::vector<std::uint8_t>& image, std::size_t offset,
             std::span<const std::uint8_t> bytes)
{
    const bool in_bounds = image.data() != nullptr && image.size() >= offset + bytes.size();
    CHECK(in_bounds);
    if (in_bounds)
    {
        std::ranges::copy(bytes, image.begin() + static_cast<std::ptrdiff_t>(offset));
    }
}

void CheckSectorImages()
{
    const auto root = TempFolder("sector-images");
    const auto track = IsoTrack();
    for (const auto stride : {kRawSectorSize, kXaSectorSize, kSectorSize})
    {
        const auto path = root / (stride == kSectorSize ? "game.iso" : "game.data");
        const auto start = stride == kSectorSize ? kSectorDataOffset : kRawSectorSize - stride;
        std::vector<std::uint8_t> data;
        for (std::size_t pos = 0; pos < track.size(); pos += kRawSectorSize)
        {
            const auto part = std::span(track).subspan(pos + start, stride);
            data.insert(data.end(), part.begin(), part.end());
        }
        WriteFile(path, data);
        const std::array entries = {
            DiscCatalogEntry{"VIDEO.STR", kCnfLba - 1U, kXaSectorSize, "", true}};
        auto disc = LocateDisc(path, {}, "SLUS_004.22", {"SLUS-00422", entries});
        CHECK((disc && VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok));
        if (disc)
        {
            CHECK(disc->ReadFile("SYSTEM.CNF") == Bytes(kCnf));
            std::array<std::uint8_t, kRawSectorSize> raw{};
            CHECK(disc->ReadSector(kCnfLba - 1U, raw.data()) == (stride != kSectorSize));
        }
        disc.reset();
        data[std::size_t{kVolumeDescriptorLba} * stride] ^= 1U;
        WriteFile(path, data);
        CHECK(!LocateDisc(path, {}, "SLUS_004.22"));
    }
    const auto bin = root / "adapter.bin";
    WriteFile(bin, track);
    auto wrapped = OpenSectorImage(OpenBinImage(bin));
    CHECK((wrapped && wrapped->ReadFile("SYSTEM.CNF") == Bytes(kCnf)));
    wrapped.reset();
    auto umd = track;
    const auto record = Record("UMD_DATA.BIN;1", kCnfLba, 1U);
    WriteAt(umd, kDirectoryOffset, record);
    WriteFile(bin, umd);
    auto psp = LocateDisc(bin, {}, "SLUS_004.22");
    CHECK((psp && VerifyDisc(*psp, "SLUS-00422", "SLUS_004.22").reason.contains("PSP UMD")));
    psp.reset();
    fs::remove_all(root);
}

void CheckInvalidImages()
{
    const fs::path folder = test_util::MakeTempDir("bof3-invalid-image");
    const fs::path bin = folder / "track.bin";
    const fs::path cue = folder / "track.cue";
    std::ofstream(cue) << "FILE \"track.bin\" BINARY\n  TRACK 01 MODE2/2352\n";
    for (const auto& path : {bin, cue})
    {
        const std::array candidates = {path};
        WriteFile(bin, {});
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));
        fs::resize_file(bin, std::uintmax_t{kVolumeDescriptorLba} * kRawSectorSize);
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));
        fs::resize_file(bin, std::uintmax_t{(kExeLba + 1U)} * kRawSectorSize);
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));

        auto track = IsoTrack();
        track.push_back(0);
        WriteFile(bin, track);
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));
        track.pop_back();
        track[(kVolumeDescriptorLba * kRawSectorSize) + 15U] = 1U;
        WriteFile(bin, track);
        CHECK(!LocateDisc(candidates, "SLUS_004.22"));

        // The directory still names the executable, but its sector is missing.
        WriteFile(bin, IsoTrack());
        fs::resize_file(bin, std::uintmax_t{kExeLba} * kRawSectorSize);
        auto disc = LocateDisc(candidates, "SLUS_004.22");
        CHECK((disc && !VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok));
    }
    fs::remove_all(folder);
}

void CheckBindSlotLbasBounds()
{
    const fs::path root = TempFolder("bof3-slot-bounds");
    WriteTree(root, true);
    const std::vector<std::uint8_t> extra(kSectorSize, 0x33);
    WriteFile(root / "BIN" / "B.STR", extra);
    WriteFile(root / "BIN" / "C.STR", extra);
    auto disc = OpenExtractedTree(root, "SLUS_004.22");

    // An incomplete slot table cannot fall back to the synthetic sector layout.
    const std::array<std::uint32_t, 1> short_slots = {99};
    disc->BindSlotLbas(short_slots);
    CHECK(!disc->ReadFile("SYSTEM.CNF"));
    CHECK(disc->TotalSectors() == 0U);

    // More subfiles (3) than subfile slots (3 - 2 = 1): must clamp and not clobber root LBAs.
    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);
    const auto a = disc->Find("BIN/A.STR");
    const auto cnf = disc->Find("SYSTEM.CNF");
    const auto exe = disc->Find("SLUS_004.22");
    CHECK((a && a->lba == kStreamLba));
    CHECK((cnf && cnf->lba == kCnfLba));
    CHECK((exe && exe->lba == kExeLba));
    CHECK(!disc->Find("BIN/B.STR"));
    CHECK(!disc->Find("BIN/C.STR"));
    CHECK(disc->ReadFile("SYSTEM.CNF") == Bytes(kCnf));
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    disc.reset();
    fs::remove_all(root);
}

void CheckCustomBootExe()
{
    const fs::path root = TempFolder("bof3-tree-custom-exe");
    const std::string cnf = "BOOT = cdrom:\\SLPS_009.90;1\n";
    const std::vector<std::uint8_t> stream(std::size_t{2U} * kXaSectorSize, kStreamFill);
    WriteFile(root / "SYSTEM.CNF", Bytes(cnf));
    WriteFile(root / "SLPS_009.90", ExeBytes());
    WriteFile(root / "BIN" / "A.STR", stream);

    CHECK(HoldsExtractedDisc(root, "SLPS_009.90"));
    CHECK(!HoldsExtractedDisc(root, "SLUS_004.22"));
    CHECK(!HoldsExtractedDisc(root, ""));

    const std::array candidates = {root};
    CHECK(LocateDisc(candidates, "SLUS_004.22") == nullptr);
    auto disc = LocateDisc(candidates, "SLPS_009.90");
    CHECK(disc != nullptr);
    if (!disc)
    {
        fs::remove_all(root);
        return;
    }

    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);
    const auto exe = disc->Find("\\slps_009.90;1");
    CHECK((exe && exe->lba == kExeLba && exe->size == ExeBytes().size()));
    CHECK(disc->ReadFile("SLPS_009.90") == ExeBytes());
    CHECK(!disc->Find("SLUS_004.22"));
    disc.reset();
    fs::remove_all(root);
}

class CViewDisc final : public IDiscSource
{
public:
    static constexpr std::uint32_t kLastLba = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kDataOffset = 24U;
    DiscFile file{.lba = kLastLba, .size = 0U};
    std::size_t last_view_size = kRawSectorSize;
    std::uint32_t reads = 0U;

    std::optional<DiscFile> Find(std::string_view /*path*/) override { return file; }

    bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

    [[nodiscard]] std::string Describe() const override { return "sector views"; }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        ++reads;
        std::ranges::fill(scratch, 0U);
        if (lba == kLastLba)
        {
            scratch[kDataOffset] = kStreamFill;
            return scratch.first(last_view_size);
        }
        return scratch;
    }
};

void CheckReadFileBounds()
{
    CViewDisc disc;
    CHECK(disc.ReadFile("empty") == std::vector<std::uint8_t>{});
    CHECK(disc.reads == 0U);

    disc.file.size = kSectorSize + 1U;
    CHECK(!disc.ReadFile("overflow"));
    CHECK(disc.reads == 0U);

    disc.file.lba = CViewDisc::kLastLba - 1U;
    disc.last_view_size = CViewDisc::kDataOffset;
    CHECK(!disc.ReadFile("short tail"));
    ++disc.last_view_size;
    std::vector<std::uint8_t> expected(kSectorSize + 1U);
    expected.back() = kStreamFill;
    CHECK(disc.ReadFile("partial tail") == expected);

    disc.file.lba = CViewDisc::kLastLba;
    disc.file.size = kSectorSize;
    disc.last_view_size = CViewDisc::kDataOffset + kSectorSize - 1U;
    CHECK(!disc.ReadFile("short sector"));
    ++disc.last_view_size;
    expected.resize(kSectorSize);
    expected.front() = kStreamFill;
    CHECK(disc.ReadFile("full sector") == expected);
}

constexpr std::string_view kArchivePath = "BIN/ETC/START.EMI";

class CMemoryDiscFiles final : public IDiscFileSystem
{
public:
    std::map<std::string_view, std::vector<std::uint8_t>> data = {
        {kArchivePath, std::vector<std::uint8_t>(kSectorSize + 1U, kStreamFill)},
        {"SYSTEM.CNF", Bytes(kCnf)},
        {"SLUS_004.22", ExeBytes()},
    };
    std::vector<DiscFileEntry> entries = {
        {.path = "BIN/ETC/START.EMI", .size = kSectorSize + 1U},
        {.path = "SYSTEM.CNF", .size = static_cast<std::uint32_t>(kCnf.size())},
        {.path = "SLUS_004.22", .size = kSectorSize + 100U},
    };

    [[nodiscard]] std::vector<DiscFileEntry> Files() const override { return entries; }

    std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                       std::span<std::uint8_t> out) override
    {
        const auto file = data.find(path);
        if (file == data.end() || offset >= file->second.size())
        {
            return 0U;
        }
        const auto& bytes = file->second;
        const auto start = static_cast<std::size_t>(offset);
        const auto count = std::min(out.size(), bytes.size() - start);
        std::copy_n(bytes.data() + start, count, out.data());
        return count;
    }

    [[nodiscard]] std::string Describe() const override { return "memory disc"; }
};

constexpr std::uint32_t kLastEntrySector = 3U;
constexpr std::uint32_t kLastEntrySize = 17U;
constexpr std::uint32_t kArchiveBytes = (kLastEntrySector + 1U) * kSectorSize;
constexpr std::uint16_t kUnknown = 0xC0DE;

std::unique_ptr<CMemoryDiscFiles> SplitEntrySector()
{
    auto files = std::make_unique<CMemoryDiscFiles>();
    auto& bytes = files->data.at(kArchivePath);
    bytes.resize(kArchiveBytes);
    files->entries.front().size = kArchiveBytes;
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        bytes[i] = static_cast<std::uint8_t>(i + (i / kSectorSize));
    }

    core::endian::WriteInt<std::uint32_t, false>(bytes.data(), 2U);
    std::memcpy(bytes.data() + 8U, "MATH_TBL", 8U);
    core::endian::WriteInt<std::uint32_t, false>(bytes.data() + 16U, kSectorSize + 1U);
    core::endian::WriteInt<std::uint32_t, false>(bytes.data() + 32U, kLastEntrySize);
    core::endian::WriteInt<std::uint16_t, false>(bytes.data() + 46U, kUnknown);
    return files;
}

void CheckPhysicalArchive()
{
    auto files = SplitEntrySector();
    auto& backing = files->data.at(kArchivePath);
    auto disc = OpenFileDisc(std::move(files), "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        return;
    }
    const std::array slots = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slots);
    const auto file = disc->Find("bin/etc/start.emi;1");
    CHECK((file && file->lba == kStreamLba && file->size == backing.size()));
    CHECK(disc->ReadFile(kArchivePath) == backing);
    std::array<std::uint8_t, kRawSectorSize> expected{};
    std::array<std::uint8_t, kRawSectorSize> actual{};
    for (std::uint32_t i = 0; i <= kLastEntrySector; ++i)
    {
        const auto offset = static_cast<std::size_t>(i) * kSectorSize;
        const auto lba = kStreamLba + i;
        ComposeSector(lba, std::span(backing).subspan(offset, kSectorSize), expected.data());
        CHECK((disc->ReadSector(lba, actual.data()) && actual == expected));
        actual.fill(0U);
        CHECK(std::ranges::equal(disc->SectorView(lba, actual), expected));
    }

    const auto last = backing.back();
    backing.pop_back();
    CHECK(!disc->ReadSector(kStreamLba + kLastEntrySector, actual.data()));
    CHECK(disc->SectorView(kStreamLba + kLastEntrySector, actual).empty());
    CHECK(!disc->ReadFile(kArchivePath));
    backing.push_back(last);
    CHECK(disc->ReadFile(kArchivePath) == backing);
}

void CheckVirtualFileDisc()
{
    auto disc = OpenFileDisc(std::make_unique<CMemoryDiscFiles>(), "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        return;
    }
    CHECK(disc->Describe() == "memory disc");
    CHECK(disc->ReadFile("system.cnf") == Bytes(kCnf));

    const std::array<std::uint32_t, 3> slots = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slots);
    const auto emi = disc->Find("bin/etc/start.emi;1");
    CHECK((emi && emi->lba == kStreamLba && emi->size == kSectorSize + 1U));
    const std::vector<std::uint8_t> expected(kSectorSize + 1U, kStreamFill);
    CHECK(disc->ReadFile("BIN/ETC/START.EMI") == expected);
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    CHECK(!disc->Find("BIN/ETC/MISSING.EMI"));
    std::array<std::uint8_t, kRawSectorSize> raw{};
    CHECK(disc->ReadSector(kStreamLba + 1U, raw.data()));
    CHECK((raw[24] == kStreamFill && raw[25] == 0U));
    CHECK(!disc->ReadSector(kStreamLba + 2U, raw.data()));
    CHECK(OpenFileDisc(nullptr, "SLUS_004.22") == nullptr);
}

void CheckLargeBootFiles()
{
    constexpr auto kMax = std::numeric_limits<std::uint32_t>::max();
    auto files = std::make_unique<CMemoryDiscFiles>();
    files->entries = {{.path = "SYSTEM.CNF", .size = kMax},
                      {.path = "SLUS_004.22", .size = kMax},
                      {.path = "LOGO/LOGO.EXE", .size = kMax}};
    auto disc = OpenFileDisc(std::move(files), "SLUS_004.22");
    CHECK((disc && !disc->Find("SYSTEM.CNF") && !disc->Find("SLUS_004.22") &&
           !disc->Find("LOGO/LOGO.EXE")));
}

void CheckVirtualFileBounds()
{
    auto duplicate = std::make_unique<CMemoryDiscFiles>();
    duplicate->entries.push_back({.path = "BIN/ETC/START.EMI", .size = 1U});
    CHECK(!OpenFileDisc(std::move(duplicate), "SLUS_004.22"));

    constexpr auto kMax = std::numeric_limits<std::uint32_t>::max();
    constexpr auto kLargeSectors = (kMax / kSectorSize) + 1U;
    auto large = std::make_unique<CMemoryDiscFiles>();
    large->entries.front().size = kMax;
    auto disc = OpenFileDisc(std::move(large), "SLUS_004.22");
    CHECK(disc != nullptr);
    if (disc)
    {
        const auto exe = disc->Find("SLUS_004.22");
        CHECK((exe && exe->lba == kLargeSectors));
        CHECK(disc->TotalSectors() == kLargeSectors + 3U);
        const auto emi = disc->Find("BIN/ETC/START.EMI");
        CHECK((emi && emi->lba == 0U && emi->size == kMax));
    }

    disc = OpenFileDisc(std::make_unique<CMemoryDiscFiles>(), "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        return;
    }

    const std::array<std::uint32_t, 3> valid = {kStreamLba, kCnfLba, kExeLba};
    const std::array<std::uint32_t, 3> overlap = {kStreamLba, kStreamLba + 1U, kExeLba};
    const std::array<std::uint32_t, 3> wrap = {0U, kCnfLba, kMax};
    std::array<std::uint8_t, kRawSectorSize> raw{};
    for (const auto& invalid : {overlap, wrap})
    {
        disc->BindSlotLbas(valid);
        CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
        disc->BindSlotLbas(invalid);
        CHECK(!disc->ReadFile("BIN/ETC/START.EMI"));
        CHECK(!disc->ReadFile("SLUS_004.22"));
        CHECK(!disc->ReadSector(kCnfLba, raw.data()));
        CHECK(!disc->ReadSector(0U, raw.data()));
        CHECK(disc->TotalSectors() == 0U);
    }
    const std::array<std::uint32_t, 3> last = {kStreamLba, kCnfLba, kMax - 2U};
    disc->BindSlotLbas(last);
    CHECK(disc->TotalSectors() == kMax);
    CHECK(disc->ReadSector(kMax - 1U, raw.data()));
    CHECK((raw[13] == 0x12 && raw[14] == 0x44));
}

void VerifyBulkPayloadParity(IDiscSource& disc, std::uint32_t start_lba, std::size_t total_bytes)
{
    std::vector<std::uint8_t> expected(total_bytes, 0U);
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    std::size_t offset = 0U;
    std::uint32_t lba = start_lba;
    while (offset < total_bytes)
    {
        const std::span<const std::uint8_t> raw = disc.SectorView(lba++, scratch);
        CHECK(raw.size() == kRawSectorSize);
        if (raw.size() != kRawSectorSize)
        {
            return;
        }
        const std::size_t chunk = std::min<std::size_t>(kSectorSize, total_bytes - offset);
        std::memcpy(expected.data() + offset, raw.data() + kSectorDataOffset, chunk);
        offset += chunk;
    }

    std::vector<std::uint8_t> actual(total_bytes, 0xCCU);
    CHECK(disc.ReadSectorsPayload(start_lba, actual));
    CHECK(actual == expected);
    // Empty span always succeeds without I/O.
    CHECK(disc.ReadSectorsPayload(start_lba, {}));
}

void CheckReadSectorsPayloadBulkParity()
{
    // Extracted tree source: multi-sector aligned + unaligned tail + out-of-range check.
    const fs::path tree_root = TempFolder("bof3-bulk-tree");
    WriteTree(tree_root, true);
    {
        auto disc = OpenExtractedTree(tree_root, "SLUS_004.22");
        CHECK(disc != nullptr);
        if (disc != nullptr)
        {
            const std::array<std::uint32_t, 3> slots = {kStreamLba, kCnfLba, kExeLba};
            disc->BindSlotLbas(slots);
            VerifyBulkPayloadParity(*disc, kExeLba, ExeBytes().size());
            VerifyBulkPayloadParity(*disc, kExeLba, kSectorSize);
            std::array<std::uint8_t, kSectorSize> bad{};
            CHECK(!disc->ReadSectorsPayload(kExeLba + 50U, bad));
        }
    }
    fs::remove_all(tree_root);

    // Cue/BIN disc image: multi-sector payload spanning consecutive LBAs + unaligned tail.
    const fs::path cue_root = TempFolder("bof3-bulk-cue");
    const fs::path bin = cue_root / "game.bin";
    const fs::path cue = cue_root / "game.cue";
    WriteFile(bin, IsoTrack());
    std::ofstream(cue) << "FILE \"game.bin\" BINARY\n  TRACK 01 MODE2/2352\n";
    {
        auto disc = LocateDisc(std::array{cue}, "SLUS_004.22");
        CHECK(disc != nullptr);
        if (disc != nullptr)
        {
            VerifyBulkPayloadParity(*disc, kVolumeDescriptorLba,
                                    (std::size_t{4U} * kSectorSize) + 73U);
            VerifyBulkPayloadParity(*disc, 0U, std::size_t{3U} * kSectorSize);
            std::array<std::uint8_t, kSectorSize> bad{};
            CHECK(!disc->ReadSectorsPayload(disc->TotalSectors(), bad));
        }
    }
    fs::remove_all(cue_root);
}

void TestDiscSources()
{
    CheckReadFileBounds();
    CheckVirtualFileDisc();
    CheckPhysicalArchive();
    CheckLargeBootFiles();
    CheckVirtualFileBounds();
    CheckTree(true);
    CheckTree(false);
    CheckTruncatedTree();
    CheckDuplicatePaths();
    CheckOversizedTreeFile();
    CheckBinDirectory();
    CheckDataFolder();
    CheckCustomBootExe();
    CheckDiscImages();
    CheckMixedFolder();
    CheckMixedStreams();
    CheckSectorImages();
    CheckInvalidImages();
    CheckBindSlotLbasBounds();
    CheckReadSectorsPayloadBulkParity();
}
} // namespace

int RunDiscTest()
{
    TestDiscSources();
    return 0;
}

} // namespace psx::test
