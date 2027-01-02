#include "engine/saves/save_transfer.h"

#include "engine/core/fs/fs.h"
#include "engine/core/text/strings.h"
#include "psx/memcard/memcard.h"
#ifdef ENGINE_SAVE_HTTP
  #include "engine/platform/net/http_client.h"
#endif
#include <algorithm>
#include <chrono>
#include <format>
#include <set>

namespace runtime
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
using Path = std::filesystem::path;
constexpr std::size_t kMaxUrl = 4096;

bool Allowed(std::string_view url)
{
#ifdef ENGINE_SAVE_HTTP
    return url.size() <= kMaxUrl &&
           platform::net::IsAllowedURL(url, platform::net::URLPolicy::Paste);
#else
    return false;
#endif
}

int PickSlot(View card, int slot, bool writing)
{
    for (int i = 1; std::cmp_less_equal(i, psx::kMemCardSlotCount); ++i)
    {
        if (slot != 0 && slot != i)
        {
            continue;
        }
        if (!psx::CanWriteSingleBlockSlot(card, i))
        {
            continue;
        }
        const bool used = psx::IsMemCardSlotOccupied(card, i);
        if (writing ? (!used || slot != 0) : used)
        {
            return i;
        }
    }
    return 0;
}

ShareText ExportSlot(View card, int requested)
{
    const auto slot = static_cast<std::size_t>(PickSlot(card, requested, false));
    if (slot == 0)
    {
        return std::unexpected("No single-block save in this slot");
    }
    const auto frame = card.subspan(slot * psx::kMemCardFrameSize, psx::kMemCardFrameSize);
    Bytes raw(frame.begin(), frame.end());
    raw.append_range(card.subspan(slot * psx::kMemCardBlockSize, psx::kMemCardBlockSize));
    return EncodeSaveString(SaveShareKind::Slot, raw);
}

bool InsertSlot(Bytes& card, const SaveShareTarget& target, View raw)
{
    if (card.empty())
    {
        psx::FormatBlankMemCard(card);
    }
    if (!psx::IsMemCardImage(card))
    {
        return false;
    }
    const int slot = PickSlot(card, target.slot, true);
    if (slot == 0)
    {
        return false;
    }
    const auto index = static_cast<std::size_t>(slot);
    if (raw.size() == psx::kMemCardBlockSize)
    {
        if (target.fallback_name.empty())
        {
            return false;
        }
        psx::WriteMemCardSlotEntry(card, slot, target.fallback_name);
    }
    else
    {
        std::ranges::copy(raw.first(psx::kMemCardFrameSize),
                          card.data() + index * psx::kMemCardFrameSize);
        if (!psx::IsMemCardSlotOccupied(card, slot) || !psx::CanWriteSingleBlockSlot(card, slot) ||
            psx::ReadMemCardSlotFilename(card, slot).empty())
        {
            return false;
        }
    }
    std::ranges::copy(raw.last(psx::kMemCardBlockSize),
                      card.data() + index * psx::kMemCardBlockSize);
    return psx::ValidateMemCardImage(card);
}

struct Change
{
    Path path;
    Bytes before;
    Bytes after;
    bool existed = false;
};

bool ReadOriginal(Change& item)
{
    item.existed = core::fs::Exists(item.path);
    if (!item.existed)
    {
        return true;
    }
    auto original = core::fs::ReadFileBytes(item.path, nullptr, kMaxShareBytes);
    if (!original || original->empty())
    {
        return false;
    }
    item.before = std::move(*original);
    return true;
}

ShareText CommitChanges(const std::vector<Change>& changes)
{
    std::string error;
    const auto suffix =
        std::format(".{}.bak", std::chrono::system_clock::now().time_since_epoch().count());
    for (const auto& item : changes)
    {
        if (!item.existed)
        {
            continue;
        }
        auto backup = item.path;
        backup += suffix;
        if (core::fs::Exists(backup) ||
            !core::fs::WriteFilePrivateAtomic(backup, item.before, &error))
        {
            return std::unexpected("Backup failed. No saves changed.");
        }
    }
    for (std::size_t i = 0; i < changes.size(); ++i)
    {
        const auto& item = changes[i];
        if (core::fs::WriteFilePrivateAtomic(item.path, item.after, &error))
        {
            continue;
        }
        bool restored = true;
        while (i > 0)
        {
            const auto& prev = changes[--i];
            std::error_code ec;
            restored &= prev.existed
                            ? core::fs::WriteFilePrivateAtomic(prev.path, prev.before, &error)
                            : std::filesystem::remove(prev.path, ec);
        }
        return std::unexpected(restored ? "Save write failed"
                                        : "Restore failed. Recover from .bak files.");
    }
    return "Save imported";
}
}

ShareText NormalizePasteUrl(std::string_view url)
{
    url = core::string::TrimAscii(url);
    if (!Allowed(url))
    {
        return std::unexpected("Expected HTTPS or local test URL");
    }
    const auto start = url.starts_with("https://") ? 8UZ : 7UZ;
    const auto slash = url.find('/', start);
    if (slash == std::string_view::npos)
    {
        return std::unexpected("Missing URL path");
    }
    const auto host = core::string::LowerAscii(url.substr(start, slash - start));
    auto id = url.substr(slash + 1);
    if (id.ends_with('/'))
    {
        id.remove_suffix(1);
    }
    if (!id.empty() && id.find_first_of("/?") == std::string_view::npos)
    {
        if (host == "pastebin.com")
        {
            return std::format("https://pastebin.com/raw/{}", id);
        }
        if (host == "dpaste.org" || host == "rentry.co" || host == "rentry.org")
        {
            return std::format("https://{}/{}/raw", host, id);
        }
    }
    return std::string(url);
}

ShareData ReadSavePaste(std::string_view input)
{
    input = core::string::TrimAscii(input);
    if (!input.starts_with("http"))
    {
        return DecodeSaveString(input);
    }
#ifdef ENGINE_SAVE_HTTP
    auto url = NormalizePasteUrl(input);
    if (!url)
    {
        return std::unexpected(url.error());
    }
    auto response = platform::net::HTTPGet(*url, kMaxShareText, platform::net::URLPolicy::Paste);
    if (!response.ok || response.body.empty())
    {
        return std::unexpected("Unable to download save text");
    }
    return DecodeSaveString(
        {reinterpret_cast<const char*>(response.body.data()), response.body.size()});
#else
    return std::unexpected("HTTP unavailable");
#endif
}

ShareText UploadSavePaste(std::string_view text, std::string_view endpoint)
{
#ifdef ENGINE_SAVE_HTTP
    if (!Allowed(endpoint) || !DecodeSaveString(text))
    {
        return std::unexpected("Invalid endpoint or save");
    }
    auto response = platform::net::HTTPPost(endpoint, text, "text/plain", "Enhanced", kMaxUrl,
                                            platform::net::URLPolicy::Paste);
    if (!response.ok || response.status < 200 || response.status >= 300)
    {
        return std::unexpected("Upload failed");
    }
    return NormalizePasteUrl(response.body);
#else
    return std::unexpected("HTTP unavailable");
#endif
}

ShareText ExportSaveShare(const SaveShareTarget& target)
{
    if (target.paths.empty() || target.paths.size() > kMaxShareCards)
    {
        return std::unexpected("Select a card");
    }
    std::vector<Bytes> cards;
    for (std::size_t i = 0; i < target.paths.size(); ++i)
    {
        std::string error;
        auto bytes = core::fs::ReadFileBytes(target.paths[i], &error, kMaxShareBytes);
        if (!bytes)
        {
            return std::unexpected("Save file unavailable");
        }
        if (target.kind == SaveShareKind::State)
        {
            return EncodeSaveString(target.kind, *bytes);
        }
        if (!psx::IsMemCardImage(*bytes))
        {
            return std::unexpected("Invalid memory card");
        }
        if (target.kind == SaveShareKind::Slot)
        {
            return ExportSlot(*bytes, target.slot);
        }
        if (target.kind == SaveShareKind::Card)
        {
            return EncodeSaveString(target.kind, *bytes);
        }
        cards.push_back(std::move(*bytes));
    }
    return EncodeCardBundle(cards);
}

ShareText ImportSaveShare(const SaveShareTarget& target, const DecodedSaveShare& data)
{
    if (target.kind != data.kind)
    {
        return std::unexpected("Select the matching save type");
    }
    const auto parts = SplitSavePayload(data.kind, data.bytes);
    if (!parts)
    {
        return std::unexpected("Invalid save payload");
    }
    std::vector<Change> changes;
    std::set<Path> paths;
    for (std::size_t index = 0; index < parts->size(); ++index)
    {
        const auto raw = (*parts)[index];
        if (raw.empty())
        {
            continue;
        }
        if (index >= target.paths.size() || !paths.insert(target.paths[index]).second)
        {
            return std::unexpected("Card unavailable or selected twice");
        }
        auto& item = changes.emplace_back();
        item.path = target.paths[index];
        if (!ReadOriginal(item))
        {
            return std::unexpected("Cannot back up current save");
        }
        if (data.kind == SaveShareKind::Slot)
        {
            item.after = item.before;
            if (!InsertSlot(item.after, target, raw))
            {
                return std::unexpected("Invalid slot or no free block");
            }
        }
        else
        {
            item.after.assign(raw.begin(), raw.end());
        }
    }
    return CommitChanges(changes);
}
}
