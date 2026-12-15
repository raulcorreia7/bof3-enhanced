#include "ui/screens/pocket_guide.h"

#include "base/fs.h"
#include "base/math.h"
#include "base/strings.h"
#include "engine/input/keybindings.h"
#include "runtime/ui_skin.h"
#include "ui/screens/menu.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine::ui
{
namespace
{

constexpr std::size_t kMaxGuideFileBytes = 8UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMinWrapCols = 24U;
constexpr std::size_t kTabSpaces = 4U;
constexpr int kWheelLines = 3;
constexpr int kPageStepMin = 6;
constexpr float kScrimAlpha = 0.62F;
constexpr float kPanelAlpha = 0.96F;
constexpr float kMarginPx = 14.0F;
constexpr float kPadPx = 12.0F;
constexpr float kRadiusFrac = 0.4F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kFontPx = 15.0F;
constexpr float kMonoFontPx = 13.5F;
constexpr float kLineStepFrac = 1.32F;
constexpr float kScrollbarWidthPx = 8.0F;
constexpr float kMonoAdvanceRatio = 0.58F;
constexpr unsigned char kAsciiPrintableMin = 0x20U;
constexpr unsigned char kUtf8LeadMin = 0x80U;
constexpr std::size_t kWrapThirdDivisor = 3U;
constexpr float kSidebarInsetPx = 4.0F;
constexpr float kSidebarActiveAlpha = 0.9F;
constexpr float kSidebarFocusBorderPx = 1.5F;
constexpr float kSidebarRadiusScale = 0.35F;
constexpr float kMatchPadPx = 4.0F;
constexpr float kMatchRadiusPx = 3.0F;
constexpr float kMatchActiveAlpha = 0.28F;
constexpr float kMatchPassiveAlpha = 0.14F;
constexpr float kScrollbarTrackAlpha = 0.35F;
constexpr float kScrollbarThumbAlpha = 0.85F;
constexpr float kScrollbarRadiusPx = 4.0F;
constexpr float kFooterHintFontScale = 0.88F;

// Verified from third_party/bof3-decomp/src/overlays/area/area189/13/area189_13.c
constexpr auto kCodexDesert = std::to_array<std::string_view>({
    "=== DESERT OF DEATH: VERIFIED CROSSING GUIDE ===",
    "",
    "IMPORTANT: The US PS1 script has a famous translation bug in Horis's",
    "notebook that says 'west' instead of 'east' twice. Enable Game Fixes >",
    "Desert Directions or follow the verified route below.",
    "",
    "STEP-BY-STEP CROSSING (TRAVEL AT NIGHT ONLY!):",
    "  1. Wait in camp until NIGHT (day drains 3 water/step; night drains 1).",
    "  2. Walk NORTH keeping the FALSE (red) star straight ahead.",
    "  3. Keep heading NORTH until the red star disappears below the horizon.",
    "     (Usually takes ~1 night; camp immediately if dawn arrives.)",
    "  4. Turn EAST (3 taps right from North, 90 deg clockwise).",
    "  5. Walk EAST for 2 full NIGHTS (camp during each day to save water).",
    "  6. Turn NORTH (3 taps left, facing the true blue North Star).",
    "  7. Walk NORTH until the Oasis cutscene triggers (Boss: Manmo).",
    "",
    "MECHANICS (VERIFIED FROM AREA 189 CODE):",
    "  Water Reserve : 240 max (0xF0). Refill with Water items in camp.",
    "  Day Clock     : 0..479 = Day (3 water/step); 480..959 = Night (1/step).",
    "  Dusk / Dawn   : +8 bonus water at transitions if reserve > 0.",
    "  Oasis Trigger : Grid X = 22..23, Y < 17 (Base Camp is Y >= 24).",
    "  16-Pt Compass : N=0  NE=3072  E=3072..0xC00  S=0x800  W=0x400.",
    "",
    "DESERT TIPS:",
    "  - Turn on Gameplay > QoL > Desert of Death Compass for live bearing.",
    "  - Royal Armor & Life Armor can be found in the desert (optional detours).",
});

// Verified from third_party/bof3-decomp/include/game/gene.h (all 18 genes in ROM order)
constexpr auto kCodexGenes = std::to_array<std::string_view>({
    "=== 18 DRAGON GENES MATRIX (ROM ORDER 1..18) ===",
    "",
    " #  Gene      Location                     Role / Primary Affinity",
    "--  --------  ---------------------------  --------------------------------",
    " 1  Flame     Dauna Mine (Story)           Fire element & breath",
    " 2  Frost     Angel Tower (Story)          Ice element & breath",
    " 3  Thunder   Mt. Zublo (Story)            Bolt element & breath",
    " 4  Shadow    Urkan Tapa (Story)           Dark/Shadow breath & speed",
    " 5  Radiance  Container Yard (Adult)       Holy element & healing aura",
    " 6  Force     Mt. Myrneg (Story)           Warrior/Kaiser core physical",
    " 7  Defender  Plant / Eyeball Chest        High DEF/HP; Behemoth/Knight",
    " 8  Eldritch  Wyndia Catacombs             Magic power; Mage/Whelp forms",
    " 9  Miracle   Steel Beach                  High-tier forms; Behemoth/Trygon",
    "10  Gross     Mt. Levett (Tidal)           Mammoth/Behemoth raw HP/PWR",
    "11  Thorn     Tidal Caves                  Status/counter hybrid forms",
    "12  Reverse   Ogre Road                    Inverts element/role combos",
    "13  Mutant    Dragnier / Desert            Wild hybrid mutations",
    "14  Unknown?  Colony / Secret Spot         Tiamat / hidden combinations",
    "15  Trance    Caer Xhan                    Myrmidon / high-crit berserk",
    "16  Failure   Myria Station                Pygmy / controlled low-AP forms",
    "17  Fusion    Dragnier (Story)             Merges active party into dragon",
    "18  Infinity  Dragnier (Story)             Kaiser Dragon (true / berserk)",
    "",
    "HIGH-IMPACT DRAGON COMBINATIONS:",
    "  True Kaiser   : Infinity + Trance + Radiance (full control, top stats!)",
    "  Warrior       : Force (+ optional element: Flame/Frost/Thunder)",
    "  Myrmidon      : Force + Trance (massive PWR + Shadowwalk/Aura)",
    "  Behemoth      : Force + Gross + Miracle (huge HP, Mammoth Charge)",
    "  Trygon        : Flame + Frost + Thunder (tri-element breath)",
    "  Tiamat        : Shadow + Unknown? (dark power, high resists)",
    "  Pygmy         : Failure + any (high evasion, low AP upkeep)",
    "  Hybrid (Rei)  : Fusion + Shadow/Force (Weretiger-style speed/PWR)",
    "  Hybrid (Nina) : Fusion + Radiance/Eldritch (magic/holy flight)",
});

// Verified from third_party/bof3-decomp/src/overlays/menu/sisyou/00/master.c
constexpr auto kCodexMasters = std::to_array<std::string_view>({
    "=== MASTERS: STAT GROWTHS & LESSON LEVELS (VERIFIED) ===",
    "",
    "Master     HP  AP PWR DEF AGL INT | Lessons (Levels Needed)",
    "---------  --  -- --- --- --- --- | ----------------------------------------",
    "Bunyan     +2  -2  +2  +1   0  -3 | RiskyBlow(2) Focus(5) SuperCombo(8)",
    "                                  | Disembowel(10)",
    "Mygas       0  +1  -1  -1   0  +2 | Frost(1) Meditation(4) MagicBall(6)",
    "                                  | Typhoon(8)",
    "Yggdrasil  -1  +1  -2  +1   0  +2 | Sanctuary(2) Recall(5) Shield(8)",
    "D'lonzo    -1  -2  +1   0  +1   0 | Monopolize(2) Intimidate(3) Steal(4)",
    "Fahl       +4   0  +1  +3  -3  -3 | Charge(2) Counter(4) Resist(6)",
    "Durandal    0   0   0   0   0   0 | Unmotivate(1) FeignSwing(2) Backhand(3)",
    "Giotto     +4  +3  -1  -1  -1  -1 | Trump(2) Berserk(5) SuddenDeath(8)",
    "Hondara     0  +1  -2   0   0  +1 | Purify(2) Kyrie(5) Benediction(8)",
    "Emitai      0  +4  -2  -2   0  +4 | Barrier(2) MindSword(4) Enlighten(6)",
    "Deis       -3  +3  +1  -3  +1  +3 | Inferno(2) Blizzard(5) Myollnir(8)",
    "                                  | Sirocco(11) Celerity(15)",
    "Hachio     +2  -2  +2  +1  -1  -1 | MightyChop(2) Demonbane(4)",
    "Bais        0   0  +1   0   0   0 | (Stat-only Master; no lessons)",
    "Lang        0   0   0  +1   0   0 | (Stat-only Master; no lessons)",
    "Lee         0   0   0   0   0  +1 | (Stat-only Master; no lessons)",
    "Wynn       +1   0   0   0   0   0 | (Stat-only Master; no lessons)",
    "Ladon      -6  -6  +2  +2  +1  +2 | Mind'sEye(3) HolyStrike(5)",
    "                                  | WardOfLight(7) Aura(9)",
    "Meryleep   -1   0  -1  -1  +2   0 | Charm(2) Shadowwalk(5) WarShout(8)",
    "",
    "LEVEL-LOCK TIP:",
    "  Use Cheats > Per-Character Level Lock to hold EXP at next_level - 1",
    "  until you apprentice under Bunyan, Mygas, Fahl, Emitai, Deis, Ladon,",
    "  or Meryleep -- then unlock and gain instant optimized level-ups!",
});

constexpr auto kCodexExamine = std::to_array<std::string_view>({
    "=== EXAMINE: TOP LEARNABLE ENEMY SKILLS ===",
    "",
    "NOTE: Peco has boosted learn odds on hard skills. Choose Cheats >",
    "Skill Learn Rate > Smooth for a pity curve that guarantees progress.",
    "",
    "Skill          Best Early/Mid Source         Notes",
    "-------------  ----------------------------  -------------------------------",
    "Blind          Goblin / Eye Goo (Cedar)      Great early accuracy debuff",
    "Burn           Mage Goo / Pyro (Mt. Glaus)   Cheap Fire AoE / elemental hit",
    "Frost          Ice Toad / Tar Man            Early Ice offense",
    "Jolt           Bolt Archer / Gonghead        Lightning offense",
    "Double Blow    Goblin / Hyper Bot            2x physical hits (combo staple)",
    "Jump           Lizard Man / Hopper           Random 0.5x-2x physical burst",
    "Pilfer         Nut Troop / Bandit            Steal without D'lonzo",
    "Distract       Eye Goo / Assassin            Lowers enemy accuracy/guard",
    "Charm          Tar Man / Nut Archer          Raises enemy drop & steal rate!",
    "Focus          Bunyan (Lv+5) / Orc           Stacks +50% physical PWR/turn",
    "Transfer       Mage / Ghost                  Pass 10 AP to ally",
    "Aura           Ladon (Lv+9) / Berserker      Holy melee strike (huge vs boss)",
    "Shadowwalk     Meryleep (Lv+5) / Berserker   Guaranteed crit physical strike!",
    "Super Combo    Bunyan (Lv+8)                 Multi-hit burst with high AGL",
    "Blitz          Mist Man / Lava Man           High-damage HP-cost strike",
    "War Shout      Meryleep (Lv+8) / Orc King    Party-wide PWR buff",
    "Mind Sword     Emitai (Lv+4)                 INT-scaling non-elemental nuke",
    "Resist         Fahl (Lv+6) / Gargoyle        Protects against status/death",
    "Snap           Scorpion / Crab               Pierces high defense",
});

constexpr auto kCodexFishing = std::to_array<std::string_view>({
    "=== FISHING & MANILLO SHOP QUICK TABLE ===",
    "",
    "FISHING BASICS & RANKS:",
    "  - Lure Types : Popper/Top (surface), Minnow/Spinner (mid), Frog/Worm (deep).",
    "  - Tech Level : Move lure in rhythm matching fish depth; watch red tension!",
    "  - Giotto     : Requires 4,000+ Fishing Points (Master Rod unlocks top spots).",
    "  - Coin Shop  : Equip Coin lure at any fishing spot to summon Manillo.",
    "",
    "KEY MANILLO SHOP TRADES (HIGH-VALUE GEAR):",
    "  Fish Caught          Location / Region         Notable Manillo Trade",
    "  -------------------  ------------------------  ---------------------------",
    "  Piranha / Bass       Early River Spots         Wisdom Fruit, Vitamin",
    "  Rainbow Trout        Rhapala / Wyndia          Belladonna, Ammonia",
    "  Martiansquid         Ogre Road / Sea Spots     Spirit Ring / Wisdom Ring",
    "  Spearfish            Coastal / Tide Spots      Ivory Charm / High Weapons",
    "  Shisu                Ocean / High-Rank Spots   Life Shard / Rare Armor",
    "  Whale                Outer Sea (Master Rod)    Aura Ring / Top Endgame Gear",
    "  Barandy              Secret Lake Spot          Ultimate accessories & stats",
    "  Angler / Man-o'-War  Deep Sea Spots            Elemental rings & boosts",
    "",
    "FISHING QOL OPTIONS (OPT-IN):",
    "  - Cheats > Fishing Line : Forgiving (1.5x) / Relaxed (2x) / No Snap",
    "  - Cheats > Never Lose Fishing Lure : Keep rare lures on line snap",
    "  - Cheats > Fish Multiplier : 1x..10x fish per catch for Manillo trades",
});

constexpr auto kCodexFairy = std::to_array<std::string_view>({
    "=== FAIRY VILLAGE QUICK REFERENCE ===",
    "",
    "CORE LOOP:",
    "  - Village progresses by 1 tick after every battle (func_801C2018).",
    "  - Keep Food stocked (assign 2-3 fairies to Hunt) so fairies never starve.",
    "  - Assign Clear (expand land) -> Build (construct rooms) -> Jobs.",
    "  - Tip: QoL > Fairy Village Speed (1x-5x) speeds up battle tick progress!",
    "",
    "KEY ROOMS & BENEFITS:",
    "  Room          Purpose & Why It Matters",
    "  ------------  -----------------------------------------------------------",
    "  Inn           Free full party rest inside Fairy Village",
    "  Item Shop     Stocks rare consumables (Magic Shard, Ammonia, Wisdom Fruit)",
    "  Weapon/Armor  High-tier endgame gear (quality scales with fairy stats)",
    "  Antique Shop  Sells rare/missable gear & accessories",
    "  Gift Shop     Produces free consumables & stat boosters over time",
    "  Copy Shop     DUPLICATES items! (Best for Ivory Charm, Spirit Ring, etc.)",
    "  Explorer      Sends fairies on expeditions for exclusive items/equipment",
    "  Casino        Mini-games & prize exchange",
    "  Music / Art   Sound test & unlockable gallery",
    "",
    "FAIRY STATS & COPY SHOP:",
    "  - High-level/high-rank fairies dramatically improve Copy Shop success",
    "    and Expedition rare loot. Save before risking unique gear in Copy Shop!",
    "  - Scholar fairies boost Village Culture to unlock all room types.",
});

constexpr std::array<CodexSection, 6> kCodexSections = {{
    {"desert", "Desert of Death", "Compass bearings, steps & water math", kCodexDesert},
    {"genes", "18 Dragon Genes", "Complete 18-gene matrix & top forms", kCodexGenes},
    {"masters", "Masters & Growths", "All 17 Masters: stats & lesson levels", kCodexMasters},
    {"examine", "Examine Skills", "Learnable enemy skills & sources", kCodexExamine},
    {"fishing", "Fishing & Manillo", "Spots, ranks & key Manillo trades", kCodexFishing},
    {"fairy", "Fairy Village", "Jobs, rooms, Copy Shop & ticks", kCodexFairy},
}};

constexpr std::array<HintSpec, 4> kGuideIndexHints = {{
    {"Open", {NavKey::Confirm, NavKey::Count}},
    {"Move", {NavKey::Up, NavKey::Down}},
    {"Tabs", {NavKey::TabPrev, NavKey::TabNext}},
    {"Close", {NavKey::Back, NavKey::Count}},
}};

constexpr std::array<HintSpec, 5> kGuideHints = {{
    {"Scroll", {NavKey::Up, NavKey::Down}},
    {"Page", {NavKey::Confirm, NavKey::Count}},
    {"Search", {NavKey::Search, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Top/End", {NavKey::First, NavKey::Last}},
}};

constexpr std::array<HintSpec, 3> kGuideSearchHints = {{
    {"Next Match", {NavKey::Confirm, NavKey::Count}},
    {"Prev/Next", {NavKey::Up, NavKey::Down}},
    {"Done", {NavKey::Back, NavKey::Count}},
}};

void EmitSfx(machine::SkinSfxId* sfx_out, machine::SkinSfxId id) noexcept
{
    if (sfx_out != nullptr)
    {
        *sfx_out = id;
    }
}

bool HasNav(NavMask fired, NavKey k) noexcept
{
    return (fired & Bit(k)) != 0U;
}

int NavDelta(NavMask fired, NavKey neg, NavKey pos) noexcept
{
    return (HasNav(fired, pos) ? 1 : 0) - (HasNav(fired, neg) ? 1 : 0);
}

bool IsGuideExtension(const std::filesystem::path& p)
{
    const std::string ext = core::LowerAscii(p.extension().string());
    return ext == ".txt" || ext == ".md";
}

std::string NormalizeRawLine(std::string_view line)
{
    std::string out;
    out.reserve(line.size());
    for (const char ch : line)
    {
        if (ch == '\r')
        {
            continue;
        }
        if (ch == '\t')
        {
            const std::size_t pad = kTabSpaces - (out.size() % kTabSpaces);
            out.append(pad, ' ');
        }
        else if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin ||
                 static_cast<unsigned char>(ch) >= kUtf8LeadMin)
        {
            out.push_back(ch);
        }
    }
    return out;
}

std::vector<std::string> SplitTextToLines(std::string_view text)
{
    std::vector<std::string> lines;
    std::size_t pos = 0U;
    while (pos <= text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        lines.push_back(NormalizeRawLine(text.substr(pos, end - pos)));
        if (nl == std::string_view::npos)
        {
            break;
        }
        pos = nl + 1U;
    }
    if (lines.empty())
    {
        lines.emplace_back();
    }
    return lines;
}

std::string LowerCaseCopy(std::string_view s)
{
    return core::LowerAscii(s);
}

bool LineMatchesQuery(std::string_view line, std::string_view lower_query)
{
    if (lower_query.empty())
    {
        return false;
    }
    return LowerCaseCopy(line).contains(lower_query);
}

std::string ActiveDocKey(const PocketGuideState& st)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        return std::string("codex:") +
               std::string(kCodexSections[static_cast<std::size_t>(idx)].id);
    }
    if (st.files.empty())
    {
        return "local:<empty>";
    }
    const int idx = core::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    return std::string("file:") + st.files[static_cast<std::size_t>(idx)].path.string();
}

void LoadEmptyLocalGuideHelp(PocketGuideState& st)
{
    st.raw_lines = {
        "No local guides found.",
        "",
        "Place .txt or .md walkthroughs/guides inside a 'guides/' folder",
        "next to the executable, your working directory, or your data folder.",
        "",
        "Searched folders:",
    };
    for (const auto& dir : st.search_dirs)
    {
        st.raw_lines.push_back("  - " + dir.string());
    }
}

void LoadActiveRawLines(PocketGuideState& st)
{
    const std::string key = ActiveDocKey(st);
    if (st.loaded_key == key && !st.raw_lines.empty())
    {
        return;
    }
    st.loaded_key = key;
    st.raw_lines.clear();
    st.wrapped_lines.clear();
    st.wrapped_cols = 0U;

    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        const auto& sec = kCodexSections[static_cast<std::size_t>(idx)];
        st.raw_lines.reserve(sec.lines.size());
        for (const std::string_view line : sec.lines)
        {
            st.raw_lines.emplace_back(line);
        }
        return;
    }
    if (st.files.empty())
    {
        LoadEmptyLocalGuideHelp(st);
        return;
    }
    const int idx = core::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    const auto& entry = st.files[static_cast<std::size_t>(idx)];
    const auto bytes = core::ReadFileBytes(entry.path);
    if (!bytes)
    {
        st.raw_lines = {"Could not read guide file:", entry.path.string()};
        return;
    }
    if (bytes->size() > kMaxGuideFileBytes)
    {
        st.raw_lines = {"Guide file exceeds 8 MiB safety limit:", entry.path.string()};
        return;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    st.raw_lines = SplitTextToLines(text);
}

void RebuildMatchesInternal(PocketGuideState& st, bool jump_to_first)
{
    st.search_matches.clear();
    st.search_cursor = -1;
    if (st.search_query.empty())
    {
        return;
    }
    const std::string lower = LowerCaseCopy(st.search_query);
    for (std::size_t i = 0U; i < st.wrapped_lines.size(); ++i)
    {
        if (LineMatchesQuery(st.wrapped_lines[i].text, lower))
        {
            st.search_matches.push_back(static_cast<int>(i));
        }
    }
    if (!st.search_matches.empty())
    {
        st.search_cursor = 0;
        if (jump_to_first)
        {
            st.SetCurrentScroll(std::max(0, st.search_matches.front() - 2));
        }
    }
}

void RecordBookmarkState(PocketGuideState& st)
{
    st.bookmarks.last_tab = static_cast<int>(st.tab);
    st.bookmarks.last_codex_section = st.codex_section;
    if (!st.files.empty())
    {
        const int idx = core::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
        const std::string& name = st.files[static_cast<std::size_t>(idx)].name;
        st.bookmarks.last_file = name;
        st.bookmarks.file_scroll[name] = std::max(0, st.file_scroll);
    }
    st.bookmarks_dirty = true;
}

int SidebarCount(const PocketGuideState& st) noexcept
{
    return st.tab == PocketGuideTab::Codex ? static_cast<int>(kCodexSections.size())
                                           : static_cast<int>(st.files.size());
}

int SidebarSelectedIndex(const PocketGuideState& st) noexcept
{
    return st.tab == PocketGuideTab::Codex ? st.codex_section : st.file_index;
}

void TryAddGuideEntry(const std::filesystem::directory_entry& entry,
                      std::set<std::filesystem::path>& seen, std::vector<LocalGuideEntry>& out)
{
    std::error_code file_ec;
    if (!entry.is_regular_file(file_ec) || file_ec || !IsGuideExtension(entry.path()))
    {
        return;
    }
    const auto norm = std::filesystem::weakly_canonical(entry.path(), file_ec);
    const auto key = file_ec ? entry.path().lexically_normal() : norm;
    const auto size = entry.file_size(file_ec);
    if (!file_ec && size <= kMaxGuideFileBytes && seen.insert(key).second)
    {
        out.push_back(LocalGuideEntry{
            .name = entry.path().filename().string(),
            .path = entry.path(),
            .byte_size = static_cast<std::size_t>(size),
        });
    }
}

void ScanGuideDirectory(const std::filesystem::path& dir, std::set<std::filesystem::path>& seen,
                        std::vector<LocalGuideEntry>& out)
{
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec) || ec)
    {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        TryAddGuideEntry(entry, seen, out);
    }
}

std::size_t MeasureWrapIndent(const std::string& normalized, std::size_t cols) noexcept
{
    std::size_t indent = 0U;
    const std::size_t limit = cols / kWrapThirdDivisor;
    while (indent < normalized.size() && indent < limit && normalized[indent] == ' ')
    {
        ++indent;
    }
    return indent;
}

std::size_t FindWrapCut(const std::string& normalized, std::size_t pos, std::size_t avail) noexcept
{
    const std::size_t cut = pos + avail;
    const std::size_t space = normalized.rfind(' ', cut);
    if (space != std::string::npos && space > pos + (avail / kWrapThirdDivisor))
    {
        return space;
    }
    return cut;
}

void WrapSingleLine(std::size_t idx, const std::string& normalized, std::size_t cols,
                    std::vector<WrappedGuideLine>& out)
{
    if (normalized.size() <= cols)
    {
        out.push_back({idx, normalized});
        return;
    }
    const std::size_t indent = MeasureWrapIndent(normalized, cols);
    std::size_t pos = 0U;
    for (bool first = true; pos < normalized.size(); first = false)
    {
        const std::size_t prefix = first ? 0U : indent;
        const std::size_t avail = cols > prefix ? cols - prefix : cols;
        const std::size_t rem = normalized.size() - pos;
        const std::size_t cut =
            rem <= avail ? normalized.size() : FindWrapCut(normalized, pos, avail);
        std::string chunk(prefix, ' ');
        chunk.append(normalized.data() + pos, cut - pos);
        out.push_back({idx, std::move(chunk)});
        pos = cut;
        while (pos < normalized.size() && normalized[pos] == ' ')
        {
            ++pos;
        }
    }
}

} // namespace

std::span<const CodexSection> BuiltInCodexSections() noexcept
{
    return kCodexSections;
}

std::vector<LocalGuideEntry> ScanLocalGuides(std::span<const std::filesystem::path> dirs)
{
    std::vector<LocalGuideEntry> out;
    std::set<std::filesystem::path> seen;
    for (const std::filesystem::path& dir : dirs)
    {
        ScanGuideDirectory(dir, seen, out);
    }
    std::ranges::sort(out,
                      [](const LocalGuideEntry& a, const LocalGuideEntry& b)
                      {
                          const std::string la = LowerCaseCopy(a.name);
                          const std::string lb = LowerCaseCopy(b.name);
                          return la != lb ? la < lb : a.path < b.path;
                      });
    return out;
}

std::vector<WrappedGuideLine> WrapMonospaceLines(std::span<const std::string> raw_lines,
                                                 std::size_t max_cols)
{
    const std::size_t cols = std::max(max_cols, kMinWrapCols);
    std::vector<WrappedGuideLine> out;
    out.reserve(raw_lines.size());
    for (std::size_t idx = 0U; idx < raw_lines.size(); ++idx)
    {
        WrapSingleLine(idx, NormalizeRawLine(raw_lines[idx]), cols, out);
    }
    if (out.empty())
    {
        out.push_back({0U, ""});
    }
    return out;
}

GuideBookmarks LoadGuideBookmarks(const std::filesystem::path& file)
{
    GuideBookmarks out{};
    if (file.empty())
    {
        return out;
    }
    const auto bytes = core::ReadFileBytes(file);
    if (!bytes)
    {
        return out;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return out;
    }
    const toml::table& root = parsed.table();
    if (const auto v = root["last_tab"].value<std::int64_t>())
    {
        out.last_tab = core::Clamp(static_cast<int>(*v), 0, 1);
    }
    if (const auto v = root["last_codex_section"].value<std::int64_t>())
    {
        out.last_codex_section =
            core::Clamp(static_cast<int>(*v), 0, static_cast<int>(kCodexSections.size()) - 1);
    }
    if (const auto v = root["last_file"].value<std::string>())
    {
        out.last_file = *v;
    }
    if (const toml::table* marks = root["bookmarks"].as_table())
    {
        for (const auto& [k, node] : *marks)
        {
            if (const auto line = node.value<std::int64_t>())
            {
                out.file_scroll[std::string(k.str())] = std::max(0, static_cast<int>(*line));
            }
        }
    }
    return out;
}

bool SaveGuideBookmarks(const std::filesystem::path& file, const GuideBookmarks& bookmarks)
{
    if (file.empty())
    {
        return false;
    }
    toml::table root;
    root.insert("last_tab", bookmarks.last_tab);
    root.insert("last_codex_section", bookmarks.last_codex_section);
    root.insert("last_file", bookmarks.last_file);
    toml::table marks;
    for (const auto& [name, line] : bookmarks.file_scroll)
    {
        marks.insert(name, line);
    }
    root.insert("bookmarks", std::move(marks));
    std::ostringstream oss;
    oss << root << '\n';
    const std::string content = oss.str();
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(content.data());
    return core::WriteFileAtomic(file, std::span<const std::uint8_t>(ptr, content.size()));
}

void PocketGuideState::Open(std::vector<std::filesystem::path> dirs,
                            std::filesystem::path bookmarks_file)
{
    search_dirs = std::move(dirs);
    bookmarks_path = std::move(bookmarks_file);
    if (!initialized)
    {
        bookmarks = LoadGuideBookmarks(bookmarks_path);
        tab = bookmarks.last_tab == 1 ? PocketGuideTab::LocalGuides : PocketGuideTab::Codex;
        codex_section = core::Clamp(bookmarks.last_codex_section, 0,
                                    static_cast<int>(kCodexSections.size()) - 1);
        initialized = true;
    }
    RescanLocalGuides();
    LoadActiveRawLines(*this);
}

void PocketGuideState::RescanLocalGuides()
{
    const std::string prev_name =
        (!files.empty() && file_index >= 0 && std::cmp_less(file_index, files.size()))
            ? files[static_cast<std::size_t>(file_index)].name
            : bookmarks.last_file;
    files = ScanLocalGuides(search_dirs);
    file_index = 0;
    if (!prev_name.empty())
    {
        for (std::size_t i = 0U; i < files.size(); ++i)
        {
            if (files[i].name == prev_name)
            {
                file_index = static_cast<int>(i);
                break;
            }
        }
    }
    if (!files.empty())
    {
        const std::string& name = files[static_cast<std::size_t>(file_index)].name;
        if (const auto it = bookmarks.file_scroll.find(name); it != bookmarks.file_scroll.end())
        {
            file_scroll = std::max(0, it->second);
        }
    }
    else
    {
        file_scroll = 0;
    }
    loaded_key.clear();
}

void PocketGuideState::FlushBookmarks()
{
    if (!bookmarks_dirty || bookmarks_path.empty())
    {
        return;
    }
    RecordBookmarkState(*this);
    if (SaveGuideBookmarks(bookmarks_path, bookmarks))
    {
        bookmarks_dirty = false;
    }
}

void PocketGuideState::SelectTab(PocketGuideTab next)
{
    if (tab == next)
    {
        return;
    }
    RecordBookmarkState(*this);
    tab = next;
    in_reader = false;
    sidebar_focused = true;
    sidebar_scroll = 0;
    search_active = false;
    search_query.clear();
    search_matches.clear();
    search_cursor = -1;
    if (tab == PocketGuideTab::LocalGuides)
    {
        RescanLocalGuides();
    }
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::OpenReader()
{
    in_reader = true;
    sidebar_focused = false;
    search_active = false;
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::CloseReader()
{
    in_reader = false;
    sidebar_focused = true;
    search_active = false;
    FlushBookmarks();
}

void PocketGuideState::SelectCodexSection(int index)
{
    const int clamped = core::Clamp(index, 0, static_cast<int>(kCodexSections.size()) - 1);
    if (clamped == codex_section && tab == PocketGuideTab::Codex)
    {
        return;
    }
    codex_section = clamped;
    codex_scroll = 0;
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::SelectFile(int index)
{
    if (files.empty())
    {
        file_index = 0;
        file_scroll = 0;
        return;
    }
    RecordBookmarkState(*this);
    const int clamped = core::Clamp(index, 0, static_cast<int>(files.size()) - 1);
    file_index = clamped;
    const std::string& name = files[static_cast<std::size_t>(clamped)].name;
    const auto it = bookmarks.file_scroll.find(name);
    file_scroll = it != bookmarks.file_scroll.end() ? std::max(0, it->second) : 0;
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::SetSearchQuery(std::string query, bool jump_to_first)
{
    if (search_query == query)
    {
        return;
    }
    search_query = std::move(query);
    if (wrapped_cols == 0U)
    {
        EnsureWrapped(kGuideDefaultWrapCols);
    }
    RebuildMatchesInternal(*this, jump_to_first);
}

void PocketGuideState::StepSearchMatch(int delta)
{
    if (search_matches.empty() || delta == 0)
    {
        return;
    }
    const int count = static_cast<int>(search_matches.size());
    if (search_cursor < 0)
    {
        search_cursor = delta > 0 ? 0 : count - 1;
    }
    else
    {
        search_cursor = core::PosMod(search_cursor + delta, count);
    }
    SetCurrentScroll(std::max(0, search_matches[static_cast<std::size_t>(search_cursor)] - 2));
}

void PocketGuideState::EnsureWrapped(std::size_t cols)
{
    LoadActiveRawLines(*this);
    const std::size_t target = std::max(cols, kMinWrapCols);
    if (wrapped_cols == target && !wrapped_lines.empty())
    {
        return;
    }
    wrapped_cols = target;
    wrapped_lines = WrapMonospaceLines(raw_lines, target);
    RebuildMatchesInternal(*this, false);
}

int PocketGuideState::CurrentScroll() const noexcept
{
    return tab == PocketGuideTab::Codex ? codex_scroll : file_scroll;
}

void PocketGuideState::SetCurrentScroll(int line)
{
    const int clamped = std::max(0, line);
    if (tab == PocketGuideTab::Codex)
    {
        codex_scroll = clamped;
    }
    else
    {
        if (file_scroll != clamped)
        {
            file_scroll = clamped;
            RecordBookmarkState(*this);
        }
    }
}

int PocketGuideState::MaxScroll(int visible_lines) const noexcept
{
    const int total = static_cast<int>(wrapped_lines.size());
    return std::max(0, total - std::max(1, visible_lines));
}

void PocketGuideState::ScrollBy(int delta_lines)
{
    SetCurrentScroll(CurrentScroll() + delta_lines);
}

namespace
{
void LayoutPocketGuideHeader(PocketGuideLayout& lay, const PocketGuideState& st, float pad) noexcept
{
    constexpr float kTabMaxWidthFrac = 0.24F;
    constexpr float kTabWidthEm = 12.5F;
    constexpr float kBackWidthEm = 6.2F;
    constexpr float kGapPadScale = 0.6F;
    constexpr float kMatchBtnEm = 2.0F;
    constexpr float kSearchFrac = 0.34F;
    constexpr float kMinSearchW = 140.0F;
    const float f = lay.font;
    const float gap = pad * kGapPadScale;
    if (!st.in_reader)
    {
        const float tab_w = std::min(lay.header.W() * kTabMaxWidthFrac, f * kTabWidthEm);
        lay.tabs[0] = {lay.header.x0, lay.header.y0, lay.header.x0 + tab_w, lay.header.y1};
        lay.tabs[1] = {lay.tabs[0].x1 + gap, lay.header.y0, lay.tabs[0].x1 + gap + tab_w,
                       lay.header.y1};
        return;
    }
    const float back_w = f * kBackWidthEm;
    lay.back_btn = {lay.header.x0, lay.header.y0, lay.header.x0 + back_w, lay.header.y1};
    const float btn_w = f * kMatchBtnEm;
    lay.match_next = {lay.header.x1 - btn_w, lay.header.y0, lay.header.x1, lay.header.y1};
    lay.match_prev = {lay.match_next.x0 - gap - btn_w, lay.header.y0, lay.match_next.x0 - gap,
                      lay.header.y1};
    const float search_w = std::max(kMinSearchW, lay.header.W() * kSearchFrac);
    const float search_x0 = std::max(lay.back_btn.x1 + gap, lay.match_prev.x0 - gap - search_w);
    lay.search_bar = {search_x0, lay.header.y0, std::max(search_x0, lay.match_prev.x0 - gap),
                      lay.header.y1};
    lay.breadcrumb = {lay.back_btn.x1 + pad, lay.header.y0,
                      std::max(lay.back_btn.x1 + pad, lay.search_bar.x0 - pad), lay.header.y1};
}

void LayoutPocketGuideSidebarRows(PocketGuideLayout& lay, const PocketGuideState& st)
{
    if (st.in_reader)
    {
        return;
    }
    constexpr float kIndexRowEm = 2.45F;
    const float row_h = std::ceil(lay.font * kIndexRowEm);
    const int side_count = SidebarCount(st);
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar.H() / row_h));
    const int side_start = core::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    lay.sidebar_rows.reserve(static_cast<std::size_t>(std::min(side_count, side_vis)));
    float ry = lay.sidebar.y0 + kSidebarInsetPx;
    for (int i = side_start; i < side_count && ry + row_h <= lay.sidebar.y1; ++i)
    {
        lay.sidebar_rows.push_back(
            {lay.sidebar.x0 + kSidebarInsetPx, ry, lay.sidebar.x1 - kSidebarInsetPx, ry + row_h});
        ry += row_h;
    }
}

void SelectSidebarItem(PocketGuideState& st, int index, std::size_t wrap_cols)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        st.SelectCodexSection(index);
    }
    else
    {
        st.SelectFile(index);
    }
    st.EnsureWrapped(wrap_cols);
}

bool ApplySearchEdits(PocketGuideState& st, const TextInputEvent& text_ev)
{
    bool changed = false;
    if (text_ev.backspace && !st.search_query.empty())
    {
        st.search_query.pop_back();
        changed = true;
    }
    for (const char ch : text_ev.text)
    {
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            st.search_query.push_back(ch);
            changed = true;
        }
    }
    return changed;
}

bool HandlePocketGuideSearchInput(PocketGuideState& st, const PocketGuideLayout& lay,
                                  const TextInputEvent& text_ev, NavMask nav_fired,
                                  const Mouse& mouse, int max_scroll, machine::SkinSfxId* sfx_out)
{
    if (text_ev.escape || HasNav(nav_fired, NavKey::Back))
    {
        st.search_active = false;
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return false;
    }
    if (ApplySearchEdits(st, text_ev))
    {
        RebuildMatchesInternal(st, true);
    }
    const bool step_next = text_ev.enter || text_ev.down || HasNav(nav_fired, NavKey::Confirm) ||
                           HasNav(nav_fired, NavKey::Down);
    const bool step_prev = text_ev.up || HasNav(nav_fired, NavKey::Up);
    if (step_next || step_prev)
    {
        st.StepSearchMatch(step_prev ? -1 : 1);
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    if (mouse.clicked && !lay.search_bar.Contains(mouse.pos))
    {
        st.search_active = false;
    }
    st.SetCurrentScroll(core::Clamp(st.CurrentScroll(), 0, max_scroll));
    return false;
}

bool HandleIndexTabClicks(PocketGuideState& st, const PocketGuideLayout& lay, const Mouse& mouse,
                          machine::SkinSfxId* sfx_out)
{
    for (int i = 0; i < 2; ++i)
    {
        if (mouse.ClickedIn(lay.tabs[static_cast<std::size_t>(i)]))
        {
            st.SelectTab(i == 0 ? PocketGuideTab::Codex : PocketGuideTab::LocalGuides);
            EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
            return true;
        }
    }
    return false;
}

void HandleIndexMouseAndWheel(PocketGuideState& st, const PocketGuideLayout& lay,
                              const Mouse& mouse, bool moved, machine::SkinSfxId* sfx_out)
{
    const int side_count = SidebarCount(st);
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    if (mouse.wheel != 0.0F && side_count > side_vis && lay.sidebar.Contains(mouse.pos))
    {
        const int delta =
            static_cast<int>(std::lround(-mouse.wheel * static_cast<float>(kWheelLines)));
        st.sidebar_scroll = core::Clamp(st.sidebar_scroll + delta, 0, side_count - side_vis);
    }
    const int side_start = core::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    for (std::size_t i = 0U; i < lay.sidebar_rows.size(); ++i)
    {
        const int idx = side_start + static_cast<int>(i);
        if (mouse.ClickedIn(lay.sidebar_rows[i]))
        {
            SelectSidebarItem(st, idx, lay.wrap_cols);
            st.OpenReader();
            EmitSfx(sfx_out, machine::SkinSfxId::Open);
            return;
        }
        if (moved && lay.sidebar_rows[i].Contains(mouse.pos))
        {
            SelectSidebarItem(st, idx, lay.wrap_cols);
        }
    }
}

void HandleIndexNav(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                    machine::SkinSfxId* sfx_out)
{
    if (const int tab_dir = NavDelta(nav_fired, NavKey::TabPrev, NavKey::TabNext); tab_dir != 0)
    {
        const int next = core::PosMod(static_cast<int>(st.tab) + tab_dir, 2);
        st.SelectTab(next == 0 ? PocketGuideTab::Codex : PocketGuideTab::LocalGuides);
        EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
        return;
    }
    const int side_count = SidebarCount(st);
    if (side_count <= 0)
    {
        return;
    }
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    if (const int dir = NavDelta(nav_fired, NavKey::Up, NavKey::Down); dir != 0)
    {
        const int cur = core::PosMod(SidebarSelectedIndex(st) + dir, side_count);
        SelectSidebarItem(st, cur, lay.wrap_cols);
        st.sidebar_scroll = core::Clamp(st.sidebar_scroll, std::max(0, cur - side_vis + 1),
                                        std::min(cur, std::max(0, side_count - side_vis)));
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    else if (HasNav(nav_fired, NavKey::Confirm) || HasNav(nav_fired, NavKey::Right))
    {
        st.OpenReader();
        EmitSfx(sfx_out, machine::SkinSfxId::Open);
    }
}

bool HandleReaderHeaderMouse(PocketGuideState& st, const PocketGuideLayout& lay, const Mouse& mouse,
                             machine::SkinSfxId* sfx_out)
{
    if (mouse.ClickedIn(lay.back_btn))
    {
        st.CloseReader();
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return true;
    }
    if (mouse.ClickedIn(lay.search_bar))
    {
        st.search_active = true;
        EmitSfx(sfx_out, machine::SkinSfxId::Open);
        return true;
    }
    if (mouse.ClickedIn(lay.match_prev) || mouse.ClickedIn(lay.match_next))
    {
        st.StepSearchMatch(mouse.ClickedIn(lay.match_prev) ? -1 : 1);
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
        return true;
    }
    return false;
}

void StepReaderPageOrMatch(PocketGuideState& st, const PocketGuideLayout& lay,
                           machine::SkinSfxId* sfx_out)
{
    if (!st.search_matches.empty())
    {
        st.StepSearchMatch(1);
    }
    else
    {
        st.ScrollBy(std::max(kPageStepMin, lay.visible_lines - 2));
    }
    EmitSfx(sfx_out, machine::SkinSfxId::Move);
}

void HandleReaderNav(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                     const Mouse& mouse, int max_scroll, machine::SkinSfxId* sfx_out)
{
    if (mouse.wheel != 0.0F && lay.panel.Contains(mouse.pos))
    {
        st.ScrollBy(static_cast<int>(std::lround(-mouse.wheel * static_cast<float>(kWheelLines))));
    }
    if (const int h_dir = NavDelta(nav_fired, NavKey::Left, NavKey::Right);
        h_dir != 0 && !st.search_matches.empty())
    {
        st.StepSearchMatch(h_dir);
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    if (const int v_dir = NavDelta(nav_fired, NavKey::Up, NavKey::Down); v_dir != 0)
    {
        st.ScrollBy(v_dir);
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    else if (HasNav(nav_fired, NavKey::First) || HasNav(nav_fired, NavKey::Last))
    {
        st.SetCurrentScroll(HasNav(nav_fired, NavKey::First) ? 0 : max_scroll);
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    else if (HasNav(nav_fired, NavKey::Confirm))
    {
        StepReaderPageOrMatch(st, lay, sfx_out);
    }
}

std::string FormatSearchBoxLabel(const PocketGuideState& st)
{
    std::string label;
    if (st.search_active)
    {
        label = std::format("/ {}_", st.search_query);
    }
    else if (!st.search_query.empty())
    {
        label = std::format("/ {}", st.search_query);
    }
    else
    {
        return "/ Search guide...";
    }
    if (!st.search_query.empty())
    {
        const int shown_match = st.search_matches.empty() ? 0 : (st.search_cursor + 1);
        label += std::format("  [{}/{}]", shown_match, st.search_matches.size());
    }
    return label;
}

std::string ActiveReaderBreadcrumb(const PocketGuideState& st)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        return std::format("BOF3 Codex > {}", kCodexSections[static_cast<std::size_t>(idx)].title);
    }
    if (st.files.empty())
    {
        return "Local Guides";
    }
    const int idx = core::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    return std::format("Local Guides > {}", st.files[static_cast<std::size_t>(idx)].name);
}

void DrawGuideIndexHeader(const Canvas& c, const PocketGuideState& st, const PocketGuideLayout& lay,
                          float pad, float radius, const theme::UiTheme& ui_theme)
{
    static constexpr std::array<std::string_view, 2> kTabLabels = {"BOF3 Codex", "Local Guides"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& tr = lay.tabs[static_cast<std::size_t>(i)];
        const bool active = static_cast<int>(st.tab) == i;
        DrawUiBox(c, tr, ui_theme, kPanelAlpha, radius * kHalf, active);
        const std::string fit = FitUiText(c, kTabLabels[static_cast<std::size_t>(i)], lay.font,
                                          tr.W() - pad, ui_theme, true);
        const Vec2 sz = MeasureUiText(c, fit, lay.font, ui_theme, true);
        DrawUiText(c, {tr.x0 + ((tr.W() - sz.x) * kHalf), tr.y0 + ((tr.H() - sz.y) * kHalf)},
                   lay.font, active ? ui_theme.accent : ui_theme.text_secondary, 1.0F, fit,
                   ui_theme, true, active);
        c.Note(ProbeKind::Label, kTabLabels[static_cast<std::size_t>(i)], tr);
    }
    const std::string_view heading = "Pocket Guide";
    const Vec2 hsz = MeasureUiText(c, heading, lay.font, ui_theme, true);
    DrawUiText(
        c,
        {lay.header.x1 - hsz.x - (pad * kHalf), lay.header.y0 + ((lay.header.H() - hsz.y) * kHalf)},
        lay.font, ui_theme.text_secondary, 1.0F, heading, ui_theme, true);
}

void DrawGuideReaderHeader(const Canvas& c, const PocketGuideState& st,
                           const PocketGuideLayout& lay, float pad, float radius,
                           const theme::UiTheme& ui_theme)
{
    constexpr float kMinSearchFitPx = 20.0F;
    DrawUiBox(c, lay.back_btn, ui_theme, kPanelAlpha, radius * kHalf, false);
    const Vec2 bsz = MeasureUiText(c, "< Back", lay.font, ui_theme, true);
    DrawUiText(c,
               {lay.back_btn.x0 + ((lay.back_btn.W() - bsz.x) * kHalf),
                lay.back_btn.y0 + ((lay.back_btn.H() - bsz.y) * kHalf)},
               lay.font, ui_theme.text_primary, 1.0F, "< Back", ui_theme, true);
    c.Note(ProbeKind::Label, "guide-back", lay.back_btn);

    const std::string crumb =
        FitUiText(c, ActiveReaderBreadcrumb(st), lay.font,
                  std::max(kMinSearchFitPx, lay.breadcrumb.W()), ui_theme, true);
    const Vec2 csz = MeasureUiText(c, crumb, lay.font, ui_theme, true);
    DrawUiText(c, {lay.breadcrumb.x0, lay.breadcrumb.y0 + ((lay.breadcrumb.H() - csz.y) * kHalf)},
               lay.font, ui_theme.accent, 1.0F, crumb, ui_theme, true);

    const std::string search_text = FormatSearchBoxLabel(st);
    DrawSearchBarBox(c,
                     SearchBarSpec{
                         .bar = lay.search_bar,
                         .prev_btn = lay.match_prev,
                         .next_btn = lay.match_next,
                         .text = search_text,
                         .font = lay.font,
                         .mono_font = lay.mono_font,
                         .pad = pad,
                         .radius = radius * kHalf,
                         .alpha = kPanelAlpha,
                         .active = st.search_active,
                         .has_text = st.search_active || !st.search_query.empty(),
                         .has_matches = !st.search_matches.empty(),
                     },
                     ui_theme);
}

void DrawGuideIndexRow(const Canvas& c, const PocketGuideState& st, const Rect& r, int idx,
                       bool sel, float pad, float radius, const PocketGuideLayout& lay,
                       const theme::UiTheme& ui_theme)
{
    constexpr float kMinItemFitPx = 40.0F;
    constexpr float kTitleColFrac = 0.42F;
    if (sel)
    {
        c.Fill(r, Color(ui_theme.card_active, kSidebarActiveAlpha), radius * kSidebarRadiusScale);
        c.Border(r, Color(ui_theme.accent), kSidebarFocusBorderPx, radius * kSidebarRadiusScale);
        c.Note(ProbeKind::Region, "focus", r);
    }
    std::string_view title;
    std::string detail;
    if (st.tab == PocketGuideTab::Codex)
    {
        const CodexSection& sec = kCodexSections[static_cast<std::size_t>(idx)];
        title = sec.title;
        detail = std::string(sec.subtitle);
    }
    else
    {
        constexpr std::size_t kBytesPerKib = 1024U;
        const LocalGuideEntry& entry = st.files[static_cast<std::size_t>(idx)];
        title = entry.name;
        detail = std::format("{} KB", std::max<std::size_t>(1U, entry.byte_size / kBytesPerKib));
    }
    const float title_w = std::max(kMinItemFitPx, r.W() * kTitleColFrac);
    const std::string fit_title = c.Fit(title, lay.font, title_w, sel);
    const Vec2 tsz = c.Measure(fit_title, lay.font, sel);
    c.Text({r.x0 + pad, r.y0 + ((r.H() - tsz.y) * kHalf)}, lay.font,
           Color(sel ? ui_theme.accent : ui_theme.text_primary), fit_title, sel);

    const float detail_x = r.x0 + pad + title_w + pad;
    const float chev_w = lay.font * 1.4F;
    const float detail_w = std::max(0.0F, (r.x1 - pad - chev_w) - detail_x);
    if (detail_w > kMinItemFitPx && !detail.empty())
    {
        const std::string fit_det = c.Fit(detail, lay.mono_font, detail_w, false);
        const Vec2 dsz = c.Measure(fit_det, lay.mono_font);
        c.Text({detail_x, r.y0 + ((r.H() - dsz.y) * kHalf)}, lay.mono_font,
               Color(ui_theme.text_secondary), fit_det);
    }
    const Vec2 csz = c.Measure(">", lay.font, true);
    c.Text({r.x1 - pad - csz.x, r.y0 + ((r.H() - csz.y) * kHalf)}, lay.font,
           Color(sel ? ui_theme.accent : ui_theme.text_muted), ">", true);
}

void DrawPocketGuideIndex(const Canvas& c, const PocketGuideState& st, const PocketGuideLayout& lay,
                          float pad, float radius, const theme::UiTheme& ui_theme)
{
    DrawUiBox(c, lay.sidebar, ui_theme, kPanelAlpha, radius * kHalf, true);
    const int side_count = SidebarCount(st);
    const int side_sel = SidebarSelectedIndex(st);
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    const int side_start = core::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    c.PushClipRect(lay.sidebar, true);
    if (side_count == 0)
    {
        c.Text({lay.sidebar.x0 + pad, lay.sidebar.y0 + pad}, lay.mono_font,
               Color(ui_theme.text_muted),
               "No local guides found. Drop .txt or .md files into a guides/ folder.");
    }
    for (std::size_t i = 0U; i < lay.sidebar_rows.size(); ++i)
    {
        const int idx = side_start + static_cast<int>(i);
        DrawGuideIndexRow(c, st, lay.sidebar_rows[i], idx, idx == side_sel, pad, radius, lay,
                          ui_theme);
    }
    c.PopClipRect();
}

void DrawGuideScrollbar(const Canvas& c, const PocketGuideLayout& lay, int scroll, int max_scroll,
                        int total, const theme::UiTheme& ui_theme)
{
    constexpr float kMinThumbPx = 24.0F;
    if (max_scroll <= 0)
    {
        return;
    }
    c.Fill(lay.scrollbar, Color(ui_theme.border, kScrollbarTrackAlpha), kScrollbarRadiusPx);
    const float frac_vis =
        static_cast<float>(lay.visible_lines) / static_cast<float>(std::max(1, total));
    const float thumb_h = std::max(kMinThumbPx, lay.scrollbar.H() * frac_vis);
    const float scroll_frac =
        static_cast<float>(scroll) / static_cast<float>(std::max(1, max_scroll));
    const float thumb_y = lay.scrollbar.y0 + ((lay.scrollbar.H() - thumb_h) * scroll_frac);
    c.Fill({lay.scrollbar.x0, thumb_y, lay.scrollbar.x1, thumb_y + thumb_h},
           Color(ui_theme.accent, kScrollbarThumbAlpha), kScrollbarRadiusPx);
}

void DrawGuideContentLine(const Canvas& c, const PocketGuideLayout& lay, const std::string& line,
                          float y, float pad, bool is_active, const std::string& lower_q,
                          const theme::UiTheme& ui_theme)
{
    if (is_active || (!lower_q.empty() && LineMatchesQuery(line, lower_q)))
    {
        const float alpha = is_active ? kMatchActiveAlpha : kMatchPassiveAlpha;
        c.Fill({lay.content.x0 + kMatchPadPx, y - 1.0F, lay.content.x1 - kMatchPadPx,
                y + lay.line_h - 1.0F},
               Color(ui_theme.accent, alpha), kMatchRadiusPx);
    }
    const bool is_heading = line.starts_with("===") || line.starts_with("# ");
    c.Text({lay.content.x0 + pad, y}, lay.mono_font,
           Color(is_heading ? ui_theme.accent : ui_theme.text_primary), line, is_heading);
}

void DrawPocketGuideContent(const Canvas& c, const PocketGuideState& st,
                            const PocketGuideLayout& lay, int scroll, int max_scroll, float pad,
                            float radius, const theme::UiTheme& ui_theme)
{
    DrawUiBox(c, lay.content, ui_theme, kPanelAlpha, radius * kHalf, !st.search_active);
    c.PushClipRect(lay.content, true);
    const std::string lower_q = LowerCaseCopy(st.search_query);
    const int active_match_line =
        (st.search_cursor >= 0 && std::cmp_less(st.search_cursor, st.search_matches.size()))
            ? st.search_matches[static_cast<std::size_t>(st.search_cursor)]
            : -1;
    const int total = static_cast<int>(st.wrapped_lines.size());
    float y = lay.content.y0 + pad;
    for (int i = scroll; i < total && y + lay.line_h <= lay.content.y1 - (pad * kHalf); ++i)
    {
        DrawGuideContentLine(c, lay, st.wrapped_lines[static_cast<std::size_t>(i)].text, y, pad,
                             i == active_match_line, lower_q, ui_theme);
        y += lay.line_h;
    }
    c.PopClipRect();
    DrawGuideScrollbar(c, lay, scroll, max_scroll, total, ui_theme);
}

bool UpdatePocketGuideIndex(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                            const Mouse& mouse, bool moved, machine::SkinSfxId* sfx_out)
{
    if (mouse.right_clicked || HasNav(nav_fired, NavKey::Back))
    {
        st.FlushBookmarks();
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return true;
    }
    if (!HandleIndexTabClicks(st, lay, mouse, sfx_out))
    {
        HandleIndexMouseAndWheel(st, lay, mouse, moved, sfx_out);
        HandleIndexNav(st, lay, nav_fired, sfx_out);
    }
    return false;
}

bool UpdatePocketGuideReader(PocketGuideState& st, const PocketGuideLayout& lay,
                             const TextInputEvent& text_ev, NavMask nav_fired, const Mouse& mouse,
                             machine::SkinSfxId* sfx_out)
{
    st.EnsureWrapped(lay.wrap_cols);
    const int max_scroll = st.MaxScroll(lay.visible_lines);
    if (st.search_active)
    {
        return HandlePocketGuideSearchInput(st, lay, text_ev, nav_fired, mouse, max_scroll,
                                            sfx_out);
    }
    if (mouse.right_clicked || HasNav(nav_fired, NavKey::Back))
    {
        st.CloseReader();
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return false;
    }
    if (HasNav(nav_fired, NavKey::Search))
    {
        st.search_active = true;
        EmitSfx(sfx_out, machine::SkinSfxId::Open);
        return false;
    }
    if (!HandleReaderHeaderMouse(st, lay, mouse, sfx_out))
    {
        HandleReaderNav(st, lay, nav_fired, mouse, max_scroll, sfx_out);
    }
    st.SetCurrentScroll(core::Clamp(st.CurrentScroll(), 0, st.MaxScroll(lay.visible_lines)));
    return false;
}

struct GuideFooterInfo
{
    std::string status;
    std::span<const HintSpec> hints;
};

GuideFooterInfo DrawPocketGuideBody(const Canvas& c, PocketGuideState& st,
                                    const PocketGuideLayout& lay, Device device, float pad,
                                    float radius, const theme::UiTheme& ui_theme)
{
    if (!st.in_reader)
    {
        DrawGuideIndexHeader(c, st, lay, pad, radius, ui_theme);
        DrawPocketGuideIndex(c, st, lay, pad, radius, ui_theme);
        const int count = SidebarCount(st);
        std::string status = st.tab == PocketGuideTab::Codex ? std::format("{} sections", count)
                                                             : std::format("{} guides", count);
        return {std::move(status), kGuideIndexHints};
    }
    st.EnsureWrapped(lay.wrap_cols);
    const int max_scroll = st.MaxScroll(lay.visible_lines);
    const int scroll = core::Clamp(st.CurrentScroll(), 0, max_scroll);
    DrawGuideReaderHeader(c, st, lay, pad, radius, ui_theme);
    DrawPocketGuideContent(c, st, lay, scroll, max_scroll, pad, radius, ui_theme);
    const std::size_t normal_count =
        device == Device::Keyboard ? kGuideHints.size() : (kGuideHints.size() - 1U);
    return {
        std::format("Line {}/{}", scroll + 1,
                    std::max(1, static_cast<int>(st.wrapped_lines.size()))),
        st.search_active ? std::span<const HintSpec>(kGuideSearchHints)
                         : std::span<const HintSpec>(kGuideHints).first(normal_count),
    };
}

bool ClickedOutsidePanel(const Rect& panel, const Mouse& mouse) noexcept
{
    if (!mouse.clicked || mouse.pos.x < 0.0F || panel.Contains(mouse.pos))
    {
        return false;
    }
    return mouse.press_pos.x < 0.0F || !panel.Contains(mouse.press_pos);
}
} // namespace

PocketGuideLayout ComputePocketGuideLayout(const Canvas& c, const PocketGuideState& st,
                                           const theme::UiTheme& ui_theme)
{
    constexpr float kHeaderEm = 2.1F;
    constexpr float kFooterEm = 1.65F;
    constexpr float kMinContentInnerPx = 60.0F;
    constexpr float kGameFramePadPx = 11.0F;
    PocketGuideLayout lay{};
    const Rect safe = c.Frame().Safe();
    const float m = c.Px(kMarginPx);
    const float pad =
        ui_theme.HasGameStyle()
            ? std::max(c.Px(kPadPx), static_cast<float>(GamePixelScale(c)) * kGameFramePadPx)
            : c.Px(kPadPx);
    lay.font = c.Px(kFontPx);
    lay.mono_font = c.Px(kMonoFontPx);
    lay.line_h = std::ceil(lay.mono_font * kLineStepFrac);
    lay.panel = {safe.x0 + m, safe.y0 + m, safe.x1 - m, safe.y1 - m};
    lay.header = {lay.panel.x0 + pad, lay.panel.y0 + pad, lay.panel.x1 - pad,
                  lay.panel.y0 + pad + (lay.font * kHeaderEm)};
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (lay.font * kFooterEm),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    LayoutPocketGuideHeader(lay, st, pad);

    const float body_y0 = lay.header.y1 + pad;
    const float body_y1 = std::max(body_y0 + lay.line_h, lay.footer.y0 - pad);
    lay.scrollbar = {lay.panel.x1 - pad - kScrollbarWidthPx, body_y0, lay.panel.x1 - pad, body_y1};
    if (!st.in_reader)
    {
        lay.sidebar = {lay.panel.x0 + pad, body_y0, lay.panel.x1 - pad, body_y1};
        LayoutPocketGuideSidebarRows(lay, st);
    }
    else
    {
        lay.content = {lay.panel.x0 + pad, body_y0, lay.scrollbar.x0 - (pad * kHalf), body_y1};
    }

    const float content_w = st.in_reader ? lay.content.W() : lay.sidebar.W();
    const float inner_w = std::max(kMinContentInnerPx, content_w - (pad * kDouble));
    const float measured_m = c.Measure("M", lay.mono_font).x;
    const float cell_w = measured_m > 1.0F ? measured_m : lay.mono_font * kMonoAdvanceRatio;
    lay.wrap_cols = std::max(kMinWrapCols, static_cast<std::size_t>(inner_w / cell_w));
    const float body_h = std::max(lay.line_h, body_y1 - body_y0);
    lay.visible_lines = std::max(1, static_cast<int>((body_h - (pad * kDouble)) / lay.line_h));
    (void)ui_theme;
    return lay;
}

bool UpdatePocketGuide(const Canvas& c, PocketGuideState& st, const TextInputEvent& text_ev,
                       NavMask nav_fired, const Mouse& mouse, const theme::UiTheme& ui_theme,
                       machine::SkinSfxId* sfx_out)
{
    const PocketGuideLayout lay = ComputePocketGuideLayout(c, st, ui_theme);
    const bool moved = mouse.pos.x != st.last_mouse.x || mouse.pos.y != st.last_mouse.y;
    st.last_mouse = mouse.pos;
    if (ClickedOutsidePanel(lay.panel, mouse))
    {
        st.search_active = false;
        st.FlushBookmarks();
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return true;
    }
    if (!st.in_reader)
    {
        return UpdatePocketGuideIndex(st, lay, nav_fired, mouse, moved, sfx_out);
    }
    return UpdatePocketGuideReader(st, lay, text_ev, nav_fired, mouse, sfx_out);
}

void DrawPocketGuide(const Canvas& c, PocketGuideState& st, Device device,
                     const Keybindings& bindings, const theme::UiTheme& ui_theme)
{
    constexpr float kGameFramePadPx = 11.0F;
    const PocketGuideLayout lay = ComputePocketGuideLayout(c, st, ui_theme);
    const float radius = lay.font * kRadiusFrac;
    const float pad =
        ui_theme.HasGameStyle()
            ? std::max(c.Px(kPadPx), static_cast<float>(GamePixelScale(c)) * kGameFramePadPx)
            : c.Px(kPadPx);

    c.Fill(c.Frame().Window(), Color(Color4{0.0F, 0.0F, 0.0F, kScrimAlpha}));
    DrawThemedPanel(c, lay.panel, ui_theme, kPanelAlpha, radius);
    c.Note(ProbeKind::Region, "pocket_guide", lay.panel);

    const GuideFooterInfo footer = DrawPocketGuideBody(c, st, lay, device, pad, radius, ui_theme);
    DrawFooterHintBar(c,
                      FooterHintBarSpec{
                          .area = lay.footer,
                          .font = lay.font,
                          .hint_font = lay.font * kFooterHintFontScale,
                          .status_font = lay.mono_font,
                          .alpha = 1.0F,
                          .pad = pad,
                          .hints = footer.hints,
                          .status = footer.status,
                          .probe_name = "pocket_guide_footer",
                          .draw_box = false,
                      },
                      device, bindings, ui_theme);
}

} // namespace engine::ui
