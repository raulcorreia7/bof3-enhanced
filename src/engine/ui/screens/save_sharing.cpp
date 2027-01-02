#include "engine/dev/console_registry.h"
#include "engine/io/worker.h"
#include "engine/platform/api/host_os.h"
#include "engine/runtime/machine.h"
#include "engine/saves/save_transfer.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "psx/memcard/memcard.h"
#include "sdk/runtime/game.h"

#include <chrono>
#include <format>
#include <future>

namespace ui::detail
{
using namespace runtime;

struct SaveSharing
{
    int scope = 0;
    int port = 0;
    int slot = 0;
    std::string input;
    std::string endpoint{kDefaultPasteEndpoint};
    bool editing_endpoint = false;
    SaveShareTarget target;
    std::future<ShareData> download;
    std::future<ShareText> upload;

    bool Busy() const { return download.valid() || upload.valid(); }
};

std::shared_ptr<SaveSharing> MakeSaveSharing()
{
    return std::make_shared<SaveSharing>();
}

namespace
{
SaveShareTarget Target(OverlayState& ov)
{
    const auto& state = *ov.sharing;
    const auto& host = ov.cfg.host;
    const auto& settings = *host.settings;
    psx::DiskCardStore store(host.save_dir);
    store.SetCardName(0, settings.memcard_slot1);
    store.SetCardName(1, settings.memcard_slot2);
    SaveShareTarget target;
    target.paths = {store.CardPath(state.port)};
    if (state.scope == 1)
    {
        target.kind = SaveShareKind::Slot;
        target.slot = state.slot;
        if (host.game && host.game->save_codec)
        {
            target.fallback_name = host.game->save_codec->DefaultSlotFilename();
        }
    }
    else if (state.scope == 2)
    {
        target.kind = SaveShareKind::Bundle;
        target.paths = {store.CardPath(0), store.CardPath(1)};
    }
    return target;
}

bool Flush(OverlayState& ov)
{
    auto& host = ov.cfg.host;
    if (host.machine && !host.machine->FlushMemoryCards())
    {
        return false;
    }
    if (host.disk_worker)
    {
        host.disk_worker->Flush();
    }
    return true;
}

ShareText CopyText(const ShareText& text, bool url)
{
    if (!text)
    {
        return std::unexpected(text.error());
    }
    const auto& os = platform::HostOs();
    os.SetClipboardText(text->c_str());
    if (os.ClipboardText() != *text)
    {
        return std::unexpected("Clipboard unavailable");
    }
    if (url)
    {
        return *text;
    }
    return std::format("Copied save string ({} chars)", text->size());
}

ShareText BeginShare(OverlayState& ov, std::string_view action)
{
    auto& state = *ov.sharing;
    if (AssistsLocked(ov) || !ov.cfg.host.settings || ov.cfg.host.save_dir.empty())
    {
        return std::unexpected("Save sharing unavailable");
    }
    if (state.Busy())
    {
        return std::unexpected("Transfer in progress");
    }
    state.target = Target(ov);
    if (action == "import")
    {
        if (state.input.empty() || state.input.size() > kMaxShareText)
        {
            return std::unexpected("Enter a save string or URL");
        }
        state.download =
            std::async(std::launch::async, [input = state.input] { return ReadSavePaste(input); });
        return "Checking save...";
    }
    if (!Flush(ov))
    {
        return std::unexpected("Cannot flush memory cards");
    }
    auto text = ExportSaveShare(state.target);
    if (!text || action == "export")
    {
        return CopyText(text, false);
    }
    state.upload = std::async(std::launch::async, [value = std::move(*text), url = state.endpoint]
                              { return UploadSavePaste(value, url); });
    return "Uploading save...";
}

ShareText FinishImport(OverlayState& ov, SaveSharing& state)
{
    auto data = state.download.get();
    if (!data)
    {
        return std::unexpected(data.error());
    }
    if (AssistsLocked(ov) || !ov.cfg.host.settings || state.target != Target(ov) || !Flush(ov))
    {
        return std::unexpected("Card changed or unavailable");
    }
    auto result = ImportSaveShare(state.target, *data);
    if (result)
    {
        if (auto* machine = ov.cfg.host.machine)
        {
            for (int i = 0; i < psx::kMemCardPortCount; ++i)
            {
                if (state.target.kind == SaveShareKind::Bundle || i == state.port)
                {
                    machine->ReloadMemoryCard(i);
                }
            }
        }
        state.input.clear();
        ov.memcard_cache.reset();
    }
    return result;
}

void Notify(OverlayState& ov, const ShareText& result)
{
    PushToast(ov, result ? *result : result.error(), result ? kAccent : ActiveTheme(ov).danger);
}

void AddShareAction(PageBuilder& builder, OverlayState& ov, std::string label,
                    const std::string& action, std::string confirm, std::string help)
{
    auto row = Action(
        std::move(label), [&ov, action] { Notify(ov, BeginShare(ov, action)); }, {},
        std::move(confirm), std::move(help));
    row.id = "share." + action;
    builder.Add(std::move(row));
}

void AddEditor(PageBuilder& builder, OverlayState& ov, bool endpoint)
{
    auto row = Action(
        endpoint ? "Paste Service" : "Save String or URL",
        [&ov, endpoint]
        {
            auto& s = *ov.sharing;
            s.editing_endpoint = endpoint;
            ov.editing_share = true;
        },
        [&ov, endpoint]
        {
            auto& s = *ov.sharing;
            const auto& value = endpoint ? s.endpoint : s.input;
            if (ov.editing_share && endpoint == s.editing_endpoint)
            {
                return value.substr(value.size() > 28 ? value.size() - 28 : 0) + "|";
            }
            if (value.empty())
            {
                return std::string("Enter text");
            }
            if (!endpoint && !value.starts_with("http"))
            {
                return std::format("{} chars", value.size());
            }
            return value.substr(0, 40);
        },
        {}, "Type or edit text. Enter finishes editing. Backspace deletes one character.");
    row.id = endpoint ? "share.endpoint" : "share.input";
    builder.Add(std::move(row));
}
}

void EditSaveShare(OverlayState& ov)
{
    auto& s = *ov.sharing;
    const auto event = ov.active_backend->ConsumeTextInput();
    auto& text = s.editing_endpoint ? s.endpoint : s.input;
    if (event.backspace && !text.empty())
    {
        text.pop_back();
    }
    for (char ch : event.text)
    {
        if (ch >= ' ' && ch <= '~' && text.size() < (s.editing_endpoint ? 4096UZ : kMaxShareText))
        {
            text.push_back(ch);
        }
    }
    if (event.escape || event.enter || ov.active_backend->Input().mouse_left_clicked ||
        ov.menu.CurrentPageID() != "play.memory_cards")
    {
        ov.editing_share = false;
    }
}

void PollSaveSharing(OverlayState& ov)
{
    auto& state = *ov.sharing;
    const auto ready = [](auto& task)
    {
        return task.valid() &&
               task.wait_for(std::chrono::seconds::zero()) == std::future_status::ready;
    };
    if (ready(state.download))
    {
        Notify(ov, FinishImport(ov, state));
    }
    if (ready(state.upload))
    {
        Notify(ov, CopyText(state.upload.get(), true));
    }
}

void AppendSaveSharing(PageBuilder& builder, OverlayState& ov)
{
    auto& state = *ov.sharing;
    builder.Group("Share Saves", "group:share");
    auto pick = [&builder](std::string id, std::string label, int& field,
                           std::vector<std::string> labels, std::string help)
    {
        auto row = Choice(
            std::move(label), std::move(labels), [&field] { return field; },
            [&field](int index) { field = index; }, std::move(help));
        row.id = std::move(id);
        builder.Add(std::move(row));
    };
    pick("share.scope", "Share Scope", state.scope,
         {"Full Memory Card", "Individual Save", "Multiple Memory Cards"},
         "Select the same scope for export and import.");
    if (state.scope != 2)
    {
        pick("share.card", "Memory Card", state.port, {"Card 1", "Card 2"},
             "Choose the source or destination card.");
    }
    if (state.scope == 1)
    {
        std::vector<std::string> slots{"Auto"};
        for (unsigned i = 1; i <= psx::kMemCardSlotCount; ++i)
        {
            slots.push_back(std::to_string(i));
        }
        pick("share.slot", "Save Slot", state.slot, std::move(slots),
             "Auto exports the first occupied single block or imports to the first free block.");
    }
    AddShareAction(builder, ov, "Export Save String", "export", {},
                   "Copy the selected save to the clipboard. No upload.");
    AddEditor(builder, ov, true);
    AddShareAction(builder, ov, "Share via Paste URL", "upload",
                   std::format("Publish {} to {}? Anyone with the link can read it.",
                               state.scope == 2   ? "both cards"
                               : state.scope == 1 ? "this save"
                                                  : "this entire card",
                               state.endpoint),
                   "Upload only after confirmation and copy the returned URL.");
    AddEditor(builder, ov, false);
    auto paste = Action("Paste from Clipboard",
                        [&ov]
                        {
                            auto& input = ov.sharing->input;
                            input = platform::HostOs().ClipboardText();
                            PushToast(ov, std::format("Pasted {} chars", input.size()));
                        });
    paste.id = "share.paste";
    builder.Add(std::move(paste));
    AddShareAction(
        builder, ov, "Import Save", "import", "Back up and replace the selected save data?",
        "Validate the string or download a raw URL. Existing cards are backed up first.");
}

void RegisterSaveSharing(ConsoleRegistry& reg, OverlayState& ov)
{
    reg.Register({"save",
                  "save export|import card|slot|cards [text or URL]",
                  "Copy or restore saves using the Memory Cards selection",
                  "save",
                  false,
                  true,
                  {},
                  [&ov](ConsoleCommandContext& ctx)
                  {
                      const auto& args = ctx.args;
                      if (args.size() < 3 || (args[1] != "export" && args[1] != "import") ||
                          (args[2] != "card" && args[2] != "slot" && args[2] != "cards"))
                      {
                          PushToast(ov, "save export|import card|slot|cards [text or URL]");
                          return;
                      }
                      auto& s = *ov.sharing;
                      s.scope = args[2] == "card" ? 0 : args[2] == "slot" ? 1 : 2;
                      if (args[1] == "import")
                      {
                          s.input = args.size() > 3 ? args[3] : platform::HostOs().ClipboardText();
                      }
                      auto result = BeginShare(ov, args[1]);
                      if (ctx.out)
                      {
                          ctx.out->push_back(
                              {.severity = result ? ConsoleSeverity::Info : ConsoleSeverity::Error,
                               .text = result ? *result : result.error()});
                      }
                  }});
}
}
