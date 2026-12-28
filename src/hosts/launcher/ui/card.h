#pragma once

#include "engine/ui/toolkit/draw_backend.h"
#include "hosts/launcher/state.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
class Canvas;
enum class StatusTone : std::uint8_t;
struct UIFrame;
struct UITheme;
}

namespace runtime
{
struct SessionSnapshot;

struct Strings
{
    std::string available_badge = "Update available";
    std::string checking_badge = "Checking for updates";
    std::string progress_badge = "Updating";
    std::string failed_badge = "Update failed";
    std::string checking_title = "Checking for updates";
    std::string checking_detail = "This only takes a moment. You can play now and update later.";
    std::string available_title = "A new version is ready";
    std::string available_detail = "Download and install it now, or keep playing and update later.";
    std::string failed_title = "The update did not finish";
    std::string update_now = "Update now";
    std::string apply_on_next_launch = "Apply on next launch";
    std::string skip_version = "Skip this version";
    std::string try_again = "Try Again";
    std::string later = "Later";
    std::string play_now = "Play Now";
    std::string downloading = "Step 1 of 4: Downloading...";
    std::string verifying = "Step 2 of 4: Verifying SHA-256...";
    std::string extracting = "Step 3 of 4: Extracting...";
    std::string preparing = "Step 4 of 4: Preparing install...";
    std::string applying = "Step 4 of 4: Installing update...";
    std::string keep_playing = "Starting Breath of Fire III";
    std::string update_ready = "Update installed";
    std::string update_ready_detail = "Starting the updated game";
    std::string content_available_badge = "Content update available";
    std::string content_available_title = "New content is ready";
    std::string content_available_detail =
        "Download and install the registered content now, or keep playing and update later.";
    std::string content_progress_title = "Updating registered content";
    std::string auto_continue_prefix = "Continuing with the current game in ";
};

struct CardModel
{
    Page page = Page::None;
    std::string badge;
    std::string heading;
    std::string versions;
    std::string title;
    std::string message;
    std::string notes;
    float progress = 0.0F;
    bool indeterminate = false;
    std::vector<CardAction> actions;
};

struct CardLayout
{
    ui::Rect card{};
    ui::Rect inner{};
    ui::Rect badge{};
    ui::Rect heading{};
    ui::Rect versions{};
    ui::Rect title{};
    ui::Rect body{};
    ui::Rect message{};
    ui::Rect notes{};
    ui::Rect progress{};
    std::vector<ui::Rect> actions;
    float heading_font = 16.0F;
    float title_font = 14.0F;
    float body_font = 12.0F;
    float note_font = 11.0F;
    float badge_font = 11.0F;
    float action_font = 12.0F;
    float radius = 6.0F;
};

[[nodiscard]] CardModel BuildCard(const SessionSnapshot& snapshot, const Strings& strings,
                                  bool show_changelog, int countdown_seconds = 0);
[[nodiscard]] std::string_view ActionLabel(CardAction action, const Strings& strings) noexcept;
[[nodiscard]] ui::StatusTone ToneForPage(Page page) noexcept;
[[nodiscard]] CardLayout LayoutCard(const ui::Canvas& c, const ui::UIFrame& frame,
                                    const CardModel& model, const Strings& strings,
                                    const ui::UITheme& ui_theme);
[[nodiscard]] int ActionAt(const CardLayout& layout, ui::Vec2 point) noexcept;
void DrawCard(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
              const Strings& strings, int focus, ui::Vec2 mouse, const ui::UITheme& ui_theme);

} // namespace launcher
