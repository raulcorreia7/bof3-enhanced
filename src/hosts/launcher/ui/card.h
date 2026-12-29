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
    std::string available_badge = "Update Available";
    std::string checking_badge = "Checking";
    std::string progress_badge = "Updating";
    std::string failed_badge = "Update Failed";
    std::string verified_badge = "SHA-256 Verified";
    std::string checking_title = "Checking for Updates";
    std::string checking_detail = "This only takes a moment. You can cancel anytime.";
    std::string available_title = "A new version is ready";
    std::string available_detail = "Verified update ready to install safely.";
    std::string failed_title = "Update Did Not Finish";
    std::string failed_fallback = "Your current version was not changed.";
    std::string update_now = "Update & Restart";
    std::string apply_on_next_launch = "Install on Restart";
    std::string skip_version = "Skip This Version";
    std::string try_again = "Try Again";
    std::string later = "Remind Later";
    std::string cancel = "Cancel";
    std::string play_now = "Play Now";
    std::string downloading = "Downloading";
    std::string verifying = "Verifying SHA-256";
    std::string extracting = "Extracting";
    std::string preparing = "Staging";
    std::string applying = "Ready to Restart";
    std::string keep_playing = "Starting Breath of Fire III";
    std::string update_ready = "Update installed";
    std::string update_ready_detail = "Starting the updated game";
    std::string content_available_badge = "Content Update";
    std::string content_available_title = "New content is ready";
    std::string content_available_detail = "Verified content update ready to install safely.";
    std::string content_progress_title = "Updating registered content";
    std::string auto_continue_prefix = "Continuing in ";
    std::string view_notes = ">  View Full Release Notes";
    std::string hide_notes = "v  Hide Full Release Notes";
};

struct CardModel
{
    Page page = Page::None;
    std::string badge;
    std::string verified_badge;
    std::string heading;
    std::string versions;
    std::string title;
    std::string message;
    std::vector<std::string> highlights;
    std::string notes;
    std::string progress_text;
    bool has_expandable_notes = false;
    bool notes_expanded = false;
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
    ui::Rect notes_toggle{};
    ui::Rect notes{};
    ui::Rect progress{};
    std::vector<ui::Rect> actions;
    bool handheld = false;
    float heading_font = 22.0F;
    float title_font = 16.0F;
    float body_font = 15.0F;
    float note_font = 13.5F;
    float badge_font = 12.0F;
    float action_font = 14.0F;
    float button_height = 48.0F;
    float radius = 12.0F;
};

[[nodiscard]] CardModel BuildCard(const SessionSnapshot& snapshot, const Strings& strings,
                                  bool show_changelog, int countdown_seconds = 0,
                                  bool notes_expanded = false);
[[nodiscard]] std::string_view ActionLabel(CardAction action, const Strings& strings) noexcept;
[[nodiscard]] ui::StatusTone ToneForPage(Page page) noexcept;
[[nodiscard]] CardLayout LayoutCard(const ui::Canvas& c, const ui::UIFrame& frame,
                                    const CardModel& model, const Strings& strings,
                                    const ui::UITheme& ui_theme);
[[nodiscard]] int ActionAt(const CardLayout& layout, ui::Vec2 point) noexcept;
void DrawCard(const ui::Canvas& c, const ui::UIFrame& frame, const CardModel& model,
              const Strings& strings, int focus, ui::Vec2 mouse, const ui::UITheme& ui_theme);

} // namespace runtime
