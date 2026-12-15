#include "console/cdrom/disc.h"
#include "game/text/text_codec.h"
#include "game/text/text_export.h"

#include "base/endian.h"
#include "base/fs.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace
{
void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::abort();
    }
}

class Fixture final : public psx::IDiscSource
{
public:
    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (path != "BIN/TEMP.EMI")
        {
            return std::nullopt;
        }
        return psx::DiscFile{0, 2 * psx::kSectorSize};
    }

    [[nodiscard]] std::string Describe() const override { return "fixture"; }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        std::array<std::uint8_t, psx::kSectorSize> bytes{};
        constexpr std::array<std::uint8_t, 10> kPayload{6, 0, 6, 0, 10, 0, 'A', 5, 0, 0};
        if (lba == 0)
        {
            bytes[0] = 1;
            std::ranges::copy(std::string_view("MATH_TBL"), bytes.begin() + 8);
            bytes[16] = static_cast<std::uint8_t>(kPayload.size());
            core::WriteLe32(bytes.data() + 20, 0x80010000);
        }
        else
        {
            std::ranges::copy(kPayload, bytes.begin());
        }
        psx::ComposeSector(lba, bytes, raw);
        return true;
    }
};

void Codec()
{
    using game::TextForm;
    constexpr std::array<std::uint8_t, 5> kMessage{'Q', 0x0f, 0, 0xff, 0};
    Check(game::DecodeText(TextForm::Dialogue, kMessage) == "Q{STYLE0F:00} {END}");
    Check(!game::DecodeText(TextForm::Resource, std::span(kMessage).first(2)));
    Check(!game::DecodeText(TextForm::Resource, std::span(kMessage).first(3)));
    Check(game::SameTextControls("A{PAGE}B{END}", "X{PAGE}Y{END}"));
    Check(!game::SameTextControls("{PAGE}{END}", "{END}{PAGE}"));
    Check(!game::SameTextControls("{COLOR:05}", "{COLOR:04}"));
    Check(!game::SameTextControls("", "}"));
    Check(!game::SameTextControls("", "{"));
    constexpr std::array<std::uint8_t, 5> kTitle{0x82, 0x60, '%', 's', 0};
    Check(game::DecodeText(TextForm::SaveTitle, kTitle) == "A{ARG}{END}");
    constexpr std::array<std::uint8_t, 3> kName{0x5d, 0, 0};
    Check(game::DecodeText(TextForm::Name, kName) == "!{END}{END}");
    constexpr std::array<std::uint8_t, 3> kCredit{'!', 9, 0};
    Check(game::DecodeText(TextForm::Credits, kCredit) == "!{TAB}{END}");
}

void Export()
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("text-test-" + std::to_string(stamp));
    std::error_code ec;
    Check(fs::create_directory(root, ec));
    Fixture disc;
    constexpr std::array<psx::DiscCatalogEntry, 1> kFiles{{{"BIN/TEMP.EMI", 0, 4096, "", false}}};
    const psx::DiscCatalog catalog{"SLUS-00422", kFiles};
    std::string report;
    const bool exported = game::ExportText(disc, catalog, root / "out", report);
    if (!exported)
    {
        std::fprintf(stderr, "%s\n", report.c_str());
    }
    Check(exported);
    const auto data = core::ReadFileBytes(root / "out/slus-00422.bin.temp.emi.0.dialogue.toml");
    if (!data)
    {
        std::abort();
    }
    const std::string content(data->begin(), data->end());
    Check(content.contains(R"("slus-00422.bin.temp.emi.0.dialogue.0" = "A{COLOR:00}{END}")"));
    Check(content.contains("# 1 aliases 0"));
    Check(!game::ExportText(disc, catalog, root / "out", report));
    Check(!game::ExportText(disc, catalog, root / "output.pk4", report));
    Check(fs::create_directory(root / ".git", ec));
    Check(!game::ExportText(disc, catalog, root / "new", report));
    Check(!fs::exists(root / "new", ec));
    fs::remove_all(root, ec);
    Check(!ec);
}
}

int main()
{
    Codec();
    Export();
}
