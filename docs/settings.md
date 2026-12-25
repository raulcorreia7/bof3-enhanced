# Settings and controls

Release builds compile save states, rewind, suspend and crash backup out (`-DBOF3_SAVE_STATES=OFF`);
use memory cards to keep progress. Developer builds can enable them with `-DBOF3_SAVE_STATES=ON`;
settings, bindings and sections below that mention them apply only to those developer builds.

[Open Settings](#open-settings) · [Controls](#controls) · [Display](#display-and-widescreen) ·
[Saves](#saves-and-the-overlay) · [Config files](#configuration-files) ·
[TOML keys](#toml-reference)

## Open settings

Select **Settings** on the title screen, or press **Escape** or **L3 + R3** during play. Use the
arrow keys or D-pad to move, **Enter** or the bottom face button to select, and **Escape** or the
right face button to go back. You can point and click in the overlay.

| To change…                               | Open                                               |
| ---------------------------------------- | -------------------------------------------------- |
| Message speed or game behavior           | **Gameplay**                                       |
| Memory cards or installed mods           | **Gameplay → Memory Cards** or **Gameplay → Mods** |
| Picture, widescreen, or filters          | **Display**                                        |
| Volume, output device, or audio behavior | **Sound**                                          |
| Gamepad layout or keyboard shortcuts     | **Controls → Controller** or **Keyboard**          |
| A setting when you know its name         | **Search Settings** in any tab                     |

To hide the title-screen shortcut, set `title_settings_shortcut = false` under `[gameplay]`.

## Language

Choose **Gameplay → Language** when a language pack is installed. Auto follows the system language.
Pick another language to switch the overlay immediately. Language catalogs come from the optional
`languages.pk4` pack in the [Mod Packs release](https://github.com/raulcorreia7/bof3-mods/releases);
see [menu languages](localization.md) for installation, coverage and overrides.

## Timing and game rules

Select **Gameplay → Game Mode Preset** (or set `mode_preset` under `[gameplay.qol]`) to apply a
curated gameplay bundle:

| Preset        | TOML value  | Behavior                                                                                                                                                                                                                       |
| ------------- | ----------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| **Off**       | `off`       | Retail PS1 rules, original RNG, 1x message speed, 0% stat scaling, and all assists off.                                                                                                                                        |
| **Balanced**  | `balanced`  | Modern RNG, 2x message speed, fast CD load, fast/auto run at 125%, light recovery, half master penalties, Balanced curve (100% stat scaling, 5% spell crit), Dragon Trial Off.                                                 |
| **Dynamic**   | `dynamic`   | Balanced QoL plus Dynamic curve (125% stat scaling, 10% spell crit), Dragon Tier II baseline, Standard AI Director, tiered bosses, and adaptive enemy packs.                                                                   |
| **Challenge** | `challenge` | Difficult tactical rules (Raw Modern RNG, no free post-battle recovery, 25% minimal field step regen, retail rewards, 125% stat scaling, 50% battle regen, 125% AP/Dragon AP), Dragon Tier V baseline, Aggressive AI Director. |
| **Overdrive** | `overdrive` | High-octane QoL and Overdrive curve (150% stat scaling, 15% spell crit, 75% AP/Dragon AP), Dragon Tier IV baseline, Standard AI Director.                                                                                      |
| **Custom**    | `custom`    | Manual gameplay settings that do not match a preset. Changing any slider after picking a preset or scaling curve is preserved across TOML save and reload.                                                                     |

Custom `schema = 1` presets can also live in `presets/<name>.toml` files or inline under
`[presets.<name>]` in `bof3.toml`. Both reuse the canonical settings table and accept any value
within each setting's hard numeric bounds (outside the ergonomic UI slider range).

UI sliders show comfortable ranges for gamepad navigation with clean step increments and hold-repeat
acceleration (`1x -> 5x -> 10x -> 25x` on D-pad Left/Right; `5x -> 10x -> 25x` on L2/R2), while
L1/R1 stay mapped to tab switching. TOML, `--set`, the Dev Console, Luau scripts, and direct UI
stepping accept signed negative and positive values on scaling, reward, economy, and offset settings
inside each setting's overflow-safe hard bounds without clamping them back down on focus or save.

Area scaling and Leveling Speed are independent of the presets: switching presets leaves them as
configured (presets that explicitly set `monster_level_scaling = "off"` keep it off). **Leveling
Speed defaults to 150%** (`0%` to `500%`; `0%` gives no EXP, `100%` is retail) and **Monster Level
Scaling (Area) defaults to Off** so Dragon Trial serves as the primary difficulty knob. Select
**Close** (`P - 1`) or another band if you want area enemies to track the party. Only `--vanilla` or
Hardcore achievements force both back to neutral (Leveling 100%, Monster Off).

| Scaling mode | Target level relative to party average `P`         |
| ------------ | -------------------------------------------------- |
| Off          | Native level `L0` unchanged (default)              |
| Under        | `P - 2`                                            |
| Close        | `P - 1`                                            |
| Equal        | `P`                                                |
| Over         | `P + 2`                                            |
| Hard         | `P + 4`                                            |
| Custom       | `P + offset` (`-50..+50`) or exact target `1..255` |

Scaling is **bidirectional**: enemies scale both **up** and **down** to `L = clamp(target, 1, 255)`
(matching `kMaxLevelUnlocked`, never forced above their native level), while positive stats and
rewards clamp to at least `1`. Enemy HP and AP cap at `32767` (`INT16_MAX`) while preserving `65535`
as the infinite sentinel.

| Stat / reward     | Scaling rule (`EvalEffectiveGrowthLevel` anchored ratio `r = g(L) / g(L0)`)                   | Cap / sentinel                              |
| ----------------- | --------------------------------------------------------------------------------------------- | ------------------------------------------- |
| HP                | Tiered exponent `r^k_hp` (`Normal 1.08`, `MiniBoss 1.12`, `MajorBoss 1.16`, `SuperBoss 1.20`) | Cap `32767`, `65535` infinite sentinel kept |
| AP                | Tiered exponent `r^k_ap` (`Normal 0.80`, `MiniBoss 0.84`, `MajorBoss 0.86`, `SuperBoss 0.88`) | Cap `32767`, `65535` infinite sentinel kept |
| Power, Int        | Tiered exponents (`PWR: 0.86..0.92`, `INT: 0.80..0.87`)                                       | Cap `32767`                                 |
| Defense           | Tiered exponent (`DEF: 0.74..0.80`, always `< PWR`)                                           | Cap `32767`                                 |
| Agility           | Tiered exponent (`AGI: 0.50..0.56`)                                                           | Cap `32767`                                 |
| Non-PWR abilities | Tiered exponent (`0.40..0.50`, no double-scale on PWR/Breath)                                 | Cap `32767`                                 |
| Enemy EXP         | Base exponent `2.00` (`+25%` boss reward bonus when scaled/active)                            | `u16` max `65535`                           |
| Enemy Zenny       | Base exponent `1.60` (`+25%` boss reward bonus when scaled/active)                            | `u16` max `65535`                           |
| Leveling Speed    | `round_half_up(exp * leveling_speed / 100)` once per share                                    | `0%` to `500%`; `2,000,000,000` ceiling     |

Positive Dragon Trial tiers also apply an extra boss bonus (`+1.2%` HP and `+0.6%` offense per tier
when bosses scale), while scripted bosses never spawn random pack reinforcements and `Standard (0)`
/ `--vanilla` remain bit-exact `1.0x`.

**Research and formula rationale:** RPG scaling sources converge on banding enemies near the party
rather than 1:1 rubber-banding: FFVIII uses roughly ±20% around party level, NetHack closes only a
quarter of the gap, and Oblivion's exact 1:1 scaling is the cautionary "leveling problem". Path of
Exile's EXP curve and BOF3's level-growth rows both grow superlinearly (BOF3 next-level EXP samples:
`10, 20, 30, 45, 68` early, `359` at L10, `1,974` at L20, `20,819` at L40), so leveling speed stays
configurable from `0%` to `500%` (default `150%`). Log-log regression across 125 regular non-boss
BOF3 area enemy records (`AREA*.EMI`, L2-L50, HP≤1200) established baseline slopes of HP 1.002, AP
0.829, Power 1.108, Defense 1.253, Agility 0.544, Intelligence 1.280, EXP 2.150, and Zenny 1.631.
Unified scaling uses an anchored piecewise growth level `g(L)` (`L + 2` through Lv 40, compressed
slope `0.28` across Lv 41-99, and `0.14` across Lv 100-255) and tiered enemy exponents (`DEF < PWR`
at every tier) across five selectable curves (`cheats.scaling_curve`, `0..4`: `Off (0)`,
`Balanced (1)`, `Dynamic (2)`, `Challenge (3)`, and `Overdrive (4)`):

| Encounter Tier | HP        | AP        | PWR       | DEF       | AGI       | INT       | Ability   |
| -------------- | --------- | --------- | --------- | --------- | --------- | --------- | --------- |
| Normal         | 1.08      | 0.80      | 0.86      | 0.74      | 0.50      | 0.80      | 0.40      |
| MiniBoss       | 1.12      | 0.84      | 0.88      | 0.76      | 0.52      | 0.83      | 0.44      |
| MajorBoss      | 1.16      | 0.86      | 0.90      | 0.78      | 0.54      | 0.85      | 0.47      |
| SuperBoss      | 1.20      | 0.88      | 0.92      | 0.80      | 0.56      | 0.87      | 0.50      |
| ScriptedEvent  | untouched | untouched | untouched | untouched | untouched | untouched | untouched |

Two explicit scaling controls configure encounter behavior independently:

- `cheats.enemy_pack_scaling` (choice `0=Off`, `1=Subtle (+1 max)`, `2=Balanced (+2 max)`,
  `3=Swarm (+3 max)`, `4=Adaptive (Dragon Trial)`, default `0`): adds extra reinforcements in normal
  random encounters only, never in bosses or scripted fights. `Adaptive` scales pack pressure with
  the active Dragon Trial tier.
- `cheats.boss_scaling_mode` (choice `0=Native/Off`, `1=Level Matched`, `2=Tiered Bosses`, default
  `0`): lets bosses stay native, match normal scaling exponents, or use tiered boss exponents.

Fixed/anomalous ROM records (Dodai 1/2, Beyd/Beyd Alt, Nina) stay classified as `ScriptedEvent` and
are untouched, rare superbosses (Berserker, ArchMage, GooKing, Drak) use `SuperBoss`, and Drak
floors its baseline at L45 to match its endgame stats (scaling both down and up from L45). Both HP
and AP preserve `65535` as an infinite sentinel and cap scaled values at `32767` (`INT16_MAX`).

All combat scaling options (`magic_int_scaling`, `battle_regen_percent`, `healing_int_scaling`,
`skill_pwr_scaling`, `crit_agi_scaling`, and `turn_speed_scaling`) and `field_step_regen_percent`
accept signed values from `-200%` to `+300%` (UI `-100%` to `+200%`) and apply hyperbolic bounded
player stat scaling with per-curve opposed bounds (`Off [85%..118%]`, `Balanced [82%..122%]`,
`Dynamic [80%..125%]`, `Challenge [76%..130%]`, `Overdrive [84%..126%]`). Enemy physical attacks
avoid double-dipping and enemy spells avoid triple-dipping. Negative `battle_regen_percent` and
`field_step_regen_percent` apply non-lethal attrition (HP stops at `1`, AP stops at `0`; party takes
10% less combat drain and Peco an extra 10% less).

All 9 typed scaling entrypoints (`ScaleEnemyStat`, `ScaleAbilityDamage`, `ScaleHealAmount`,
`ScaleItemEffect`, `ScaleRegenStep`, `ScaleHazardDamage`, `ScaleReward`, `ScaleEconomyPrice`,
`ScaleAdventureRate`) cover every mechanic without double-scaling:

| Mechanic / Category                                | Behavior & Closed-Loop Pairing                                                   |
| -------------------------------------------------- | -------------------------------------------------------------------------------- |
| Physical Attack                                    | `PWR + AGI/2` vs `DEF + AGI/4`; no enemy level double-scale                      |
| Hybrid Physical                                    | `primary_stat + secondary_stat/2` (`max_hp / 4` normalized) vs `DEF + AGI/4`     |
| Magic Attack & Dragon                              | Enemy `0.90` power + `INT` vs defender `INT`                                     |
| Breath                                             | HP-normalized (`max_hp` vs `max_hp/2 + level*4`); no enemy level double-scale    |
| Drain HP                                           | Enemy `0.90` power + `primary_stat` (`PWR` or `INT`) vs matching defender stat   |
| Drain AP (`HOOK_HIT_AP`)                           | Positive: enemy `0.90` + dampened `INT` (`800` divisor); negative: heal/item     |
| Heal & Revive (`HOOK_HEAL_AMOUNT` + `HOOK_HIT_HP`) | `INT` + triage urgency on wounded targets; never double-scaled in `HOOK_HIT_HP`  |
| `%HP` Gravity & Instant Death                      | Always passed through untouched (never multiplied by enemy level)                |
| Status, Stat Change, Cleanse, Utility              | Passed through untouched; boss status immunities stay intact                     |
| Combat Items (HP / AP / Attack)                    | Pools scale by `sqrt(max_pool / 999)` + `0.5x` INT + triage; attacks use INT     |
| Equipment Regen (`HOOK_EQUIP_REGEN`)               | `sqrt(max_hp / 500)` + positive field regen boost, clamped `1..999`              |
| Field Hazards (`HOOK_FLOOR_DAMAGE`)                | `sqrt(max_hp / 999)` when enemy scaling is active, softened for party, cap `255` |
| Economy (`HOOK_INN_COST`, Shop, AP / Dragon AP)    | Shop `10%..300%`, AP `0%..300%`, bit-exact vanilla at `100%`                     |
| Adventure (Casino, Fairy, Fishing Bite, Rates)     | Multipliers `0..10x` (Fairy `1..10x`), rates `0%..500%`, difficulty reward loop  |

```mermaid
flowchart LR
    P["Party & Enemy Stats"] --> C["Shared ScaleCurve (5 curves: Off .. Overdrive)"]
    C --> O["Opposed Tug-of-War [76%..130%] + Triage [100%..115%]"]
    O --> B["Combat: Physical / Hybrid / Magic / Breath / Drains / Heals / Items"]
    L["Scaled Enemy Level Delta + Pack Size"] --> D["Encounter Difficulty [100%..150%]"]
    D --> R["Battle EXP / Zenny / Drop / Steal / Learn"]
    R --> P
```

Practical RPG bounds keep tuning responsive without extreme overflow-prone settings: enemy offset
`-50..+50` (target `0..255`), Dragon Trial `-5..+16` (Whelp V..Standard..Brood XII..Kaiser XVI),
combat and step regen `-200%..+300%`, leveling speed `0%..500%`, bench EXP `0%..200%`, encounter
rate `0%..400%`, AP and dragon AP cost `0%..300%`, shop buy/sell `10%..300%`, fast run speed
`50%..300%`, multipliers `0..10x` (fairy speed `1..10x`), and learn / steal / escape rates
`0%..500%`.

| Dragon Trial (`cheats.dragon_trial`) | HP          | AP / Core / DEF / Ability                                 | AGI         | Pack Pressure     | Rewards (EXP / Zenny / Rates)                  |
| ------------------------------------ | ----------- | --------------------------------------------------------- | ----------- | ----------------- | ---------------------------------------------- |
| `-5 .. -1` (Whelp V .. I)            | `0.86^(-t)` | `0.92^(-t)`                                               | `0.95^(-t)` | Softer packs      | `max(0.70, 0.94^(-t))`, rate bonus `+0%`       |
| `0` (Standard / Vanilla)             | `1.00x`     | `1.00x`                                                   | `1.00x`     | Retail (`+0`)     | `1.00x`, rate bonus `+0%` (bit-exact identity) |
| `+1 .. +12` (Brood I .. XII)         | `1.10^t`    | AP `1.06^t`, Core `1.032^t`, DEF `1.016^t`, Abl `1.035^t` | `1.015^t`   | `+(t / 4)` extras | EXP `1.14^t`, Zenny `1.12^t`, rates `+8% * t`  |
| `+13 .. +16` (Kaiser XIII .. XVI)    | `1.10^t`    | AP `1.06^t`, Core `1.032^t`, DEF `1.016^t`, Abl `1.035^t` | `1.015^t`   | `+(t / 4)` extras | EXP `1.14^t`, Zenny `1.12^t`, rates `+8% * t`  |

Unified JRPG scaling composes three complementary primitives aligned with BoF3's native physical
(`PWR - DEF`), magic (`(INT + 100) * (100 - DefINT / 5)`), and HP-based breath mechanics:

- **Hyperbolic diminishing returns** (`max_cap * raw / (raw + half_k)`, `half_k = 250` for magic
  ward past retail's 250 INT cap) keeps asymptotic defenses and bonuses from breaking into 100%
  immunity or zero-damage stalemates.
- **Anchored piecewise power curve** `(g(L) / g(L0))^k` scales normal enemy HP (`1.08`), PWR
  (`0.86`), DEF (`0.74`), INT (`0.80`), AP (`0.80`), AGI (`0.50`), non-PWR abilities (`0.40`), EXP
  (`2.00`), and Zenny (`1.60`), rising across `MiniBoss`, `MajorBoss`, and `SuperBoss` tiers.
- **Logarithmic post-99 progression** (`EvalDragonTrialProgression`) stays `1.0` when `tier <= 0`,
  `L <= 99`, or `max_level <= 99`, and scales by `1.0 + 0.08 * ln(1 + (L - 99) / 50) * (t / 16)` for
  unlocked Lv 100-255 parties (`sqrt` of that pressure applies to AP, Core, and Ability
  multipliers).

`HOOK_CRIT_CHANCE` applies the agility critical curve opposed by defender Agility whenever invoked
by battle hooks, preserving the exact retail `RANDOM_MASK(1)` path when unmodified.
`cheats.max_level` unlocks party progression from `99` up to `255` with extended growth rows and
lifted HP/AP/stat caps. Field movement speed (`qol.fast_run_speed`) spans `50% to 300%` for **both
walking and running** using an overflow-safe harmonic Bresenham cadence over
`g_RouteSpeedScale[1..5]`.

With **Close** (`P - 1`) selected, area enemies scale down or up near the party average while
keeping a slight player edge; **Under** is easier, **Equal** is neutral, and **Over/Hard** push the
target above the party for a deliberate challenge. **Off** (the default) leaves native enemy levels
untouched.

- Mods can observe or replace these values through the `ENEMY_LEVEL`, `ENEMY_STAT`, `ENEMY_EXP`, and
  `ENEMY_SPAWN` hooks (`battle.enemy_level`, `battle.enemy_stat`, `battle.enemy_exp` in the
  [Mod API](mod-api.md)).

**Gameplay → Startup & Title → Faster Title Load** shortens the wait between the opening logo and
intro. Turn it off for the original timing. The movie itself plays at its normal speed.

**Gameplay → Cheats & Assists → Combat & Survival → Random Rolls** (or `[cheats.battle] rng`)
defaults to **Original (PS1)**, the retail PS1 generator with zero roll modifiers. All non-retail
modes derive each roll from the current seed with SplitMix64 into a xoshiro256++ state while
advancing the same seed once per draw, keeping snapshot layouts unchanged:

- `original`: **Original (PS1)**, exact retail PS1 LCG (forced under `--vanilla` and Hardcore).
- `modern`: **Modern (Fair)**, xoshiro256++ plus built-in bad-luck protection across Examine,
  Escape, Steal, Drops, Crits, and 2RN hit rolls so switching from Original is never harder to
  learn.
- `lucky`: **Lucky (Generous)**, xoshiro256++ plus faster pity, boosted player-favored rolls, and an
  extra `+5%` party edge on curved combat scaling.
- `raw_modern`: **Modern (Unbiased)**, pure xoshiro256++ with zero pity or fairness modifiers.

Other values invalidate the settings file. In developer builds with save states enabled, rewinding
or loading a state restores that state's mode. A memory card uses your current selection. Choose
Original (PS1) for recorded routes made with the original rolls.

**Gameplay → Game Fixes** offers two independent switches. Both start off.

- **Desert Directions** corrects two turns in the US route notes. It leaves the disc untouched.
- **Keep Unequipped Gear** preserves gear when you cancel a queued item after changing equipment in
  battle. Enable it before changing gear. It cannot recover an item lost earlier.

**Party Change Anywhere** (`cheats.party_change_anywhere`: `off`, `joined`, or `all`, default `off`)
lets you swap party members outside retail camp/tent checks. For retail triples, Enhanced uses the
exact retail `PL`/`PLP`/`BPLD`/`BPLU` archive slot (`0..18`); for non-retail triples, it falls back
to the closest donor retail archive (`FindBestDonorPartyArchive`, preferring a lead-member match)
with `Party_MemberLoadSprite` and area-table bounds safety guards. Runtime CD/EMI section splicing
for arbitrary non-retail triples is deferred to post-v0.8.0.

## Controls

A keyboard or any SDL gamepad drives pad 0. Connect or reconnect gamepads during play. Change
bindings in the overlay or under `[input.keys]` and `[input.pad]`. Any omitted bindings use their
defaults.

The left stick maps to the game's eight directions (`left_deadzone` and `left_diagonal`). The right
stick turns the camera (`l1` and `r1`, using `right_deadzone`) and the triggers act as `l2` and `r2`
(`trigger_threshold`). These adapter settings leave game timing intact and do not change menu
navigation: overlay menus, settings, pickers and dialogs use a separate UI stick deadzone with
direction hysteresis, immediate first press and calmer hold-to-repeat cadence. The game uses a
digital pad (`PadInit(0)`) and has no native rumble output. Enhanced can pulse the last active
gamepad for battle impacts, field events, minigames, and menu interactions, plus optional
present-time visual micro-shake on heavy impacts. Open **Controls → Options** to set **Controller
Vibration** (`0-100%`, default `0`), toggle the **Combat**, **Field & Minigame**, and **Menu & UI**
categories, adjust **Impact Screen Shake** (`0-100%`, default `0`), or click **Test Vibration**
while paused. Changes apply immediately. Classic and Enhanced's `--vanilla` mode do not expose these
settings.

### Feedback design

Haptic and camera feedback follow three accessibility rules: critical state is always shown and
heard as well as felt, every category and the master strength can be disabled independently
([Apple HIG](https://developer.apple.com/design/human-interface-guidelines/playing-haptics),
[Xbox XAG 110](https://learn.microsoft.com/en-us/xbox/accessibility/xbox-accessibility-guidelines/110)),
and defaults stay gentle (`0%` vibration/shake) so players opt in.

Patterns use short taps for UI and fishing ticks, and attack/sustain/release envelopes for heavy
impacts, crits, transformations and outcomes, with distinct motor/trigger signatures for incoming
versus outgoing attacks and the qualitative principles from
[Juicy Haptic Design (CHI 2021)](https://dl.acm.org/doi/10.1145/3411764.3445463). The mixer runs two
channels (**Bed** for casts, healing, tension ticks, and UI; **Impact** for hits, crits, KOs, roars,
and hazards) so a spell cast never swallows a simultaneous hit and resumes cleanly afterward.
Priority and per-cue cooldowns protect important punctuation (battle start, KO, victory/defeat) and
prevent sustained rumble fatigue; same-tick combat hits coalesce with crit promotion and bounded
intensity escalation, and mod-supplied rumble is capped at 2 seconds with a 16 ms anti-spam
interval. Screen shake is capped at 2.4 logical pixels at 100% and decays quadratically, reflecting
the [CHI 2026 hit-feedback adjustment study](https://dl.acm.org/doi/10.1145/3772363.3798911)
preference for conservative, customizable feedback and the
[impact-feel findings](https://arxiv.org/html/2208.06155v3) that restrained camera motion and
coherent cues (see also
[Vlambeer's Art of Screenshake](https://www.youtube.com/watch?v=AJdEqssNZ-U)) outperform raw
amplitude.

Combat and field events carry a compact 1-byte `style` tag (low nibble flavor + high-nibble flags)
that modulates motor balance and shake within the same safety caps without changing the event size:

- **Severity scaling:** incoming damage scales with a square-root share of target max HP, outgoing
  damage combines a flat floor with target max-HP share (marking crits, kills, and heavy hits as
  `Severe`), and field floor hazards scale with leader max HP (`Severe` at ≥20% HP or ≥50 damage).
- **Spell, element, and visual alignment:** `Fire`, `Frost`, `Electric`, `Earth`, `Wind`, `Holy`,
  `Psionic`, dragon `Breath`, and non-elemental `HeavyVisual` ultimates shift low/high motor
  balance, trigger accents, and shake (e.g., `Earth` favors bass and rumble; `Frost` and `Electric`
  favor sharp high-frequency texture). AoE nukes and high-power spells add `Severe`, while heals and
  buffs stay lighter.
- **Boss emphasis:** battles with `boss_flags` set add the `Boss` flag to starts, hits, KOs,
  defeats, Super Combo punches, and victories, giving extra bass, trigger punch, and shake while
  staying under the 2.4-pixel shake ceiling.

Overlay UI sounds now map to the same `Menu & UI` haptic category (`Move`, `Toggle`, `Open`,
`Confirm`, `Decide`, `Cancel`, `Error`), so settings, store, dialog, and Dev Room interactions get
controller feedback even though they are rendered by Enhanced rather than the retail UI. Fishing's
area sound bank is mapped as a complete table, including the previously missing bite cue
(`SND_BANK_AREA 6` → `FishingBite`). Unused legacy cues (`LightHit`, `HeavyHit`, `Crit`) and the
dead enabled-mask query were removed.

Hook observers and mod hook dispatch share `game::IListener` (`src/game/listener.h`), whose
`OnHookValue`/`OnHookEvent` callbacks default to pass-through/no-op behavior. `FeedbackListener` and
`ModListener` override only what they need; `SetHookListener` adapts an `IListener` onto a hook slot
without changing the C hook ABI. SE dispatch and hook-slot listener selection use compact
switch/table dispatch instead of parallel if-cascades.

### Input responsiveness

Overlay navigation acknowledges a fresh press on the first frame and waits 0.36 s (digital pad) or
0.44 s (analog stick) before hold-repeat, then ramps the repeat interval down to 90 ms. After a view
or dialog transition, a held direction is buffered and re-engaged after a 300 ms debounce instead of
being dropped until release; opening the overlay or changing modes keeps the stricter release re-arm
so the opening press cannot activate a row. Confirm, cancel, and grid-action audio cues are emitted
before action callbacks run, so slow or view-changing work never delays the acknowledgment.
Background mod downloads are queued by the store worker and show a pending "Installing..." row
immediately.

Dialogue text speed follows **Message Speed** (`1x`, `2x`, `4x`, or instant). In addition to the
game's built-in hold-to-speed-up button, pressing a button while text is revealing now completes the
current page immediately rather than being discarded; the next page starts armed so the same press
cannot skip two pages. This follows the 100 ms interactive-feedback target
([NN/g visibility of system status](https://www.nngroup.com/articles/visibility-system-status),
[MDN responsiveness goal](https://developer.mozilla.org/en-US/docs/Web/Performance/Guides/How_long_is_too_long),
[web.dev RAIL](https://web.dev/articles/rail)).

Join buttons with `+` to make a chord. The default **L3 + R3** chord opens the overlay and **Back +
Start** opens help. The overlay consumes those chords before they reach the game. **Guide** is
unbound by default so Steam and operating system overlays can use it.

Hold **L3** to fast-forward at the configured speed. Release it to return to the previous speed.
**Tab** keeps its own hold or toggle mode. Remap `fast_forward_hold` under **Controls →
Controller**. If you already assigned **L3** alone to another action, that binding takes priority on
upgrade.

Tap **G** or **R3** to open the radial menu. Point with either stick or the mouse. Left and right
step through the actions. Up and down jump to the top and bottom positions. Confirm or click to run
an action. Press Back, **G** or **R3** to close without activating the highlighted action.

- On **Fast-Forward**, use **Q/E**, the shoulder buttons or the mouse wheel to change speed. Confirm
  to toggle fast-forward. Back keeps the selected speed without toggling.
- Fast Run speed defaults to 150% (`qol.fast_run_speed`, range 15-400%). Change it from the overlay
  menu: **Gameplay → Movement & World → Fast Run Speed**, or by adjusting the radial **Fast Run**
  wedge while the overlay is open. It is not changed during play by shoulder buttons, keyboard
  shortcuts, or the mouse wheel. **Always Run** uses the configured speed even when Fast Run is off.
  Confirm the radial **Fast Run** wedge to toggle Fast Run; adjusting its speed keeps the toggle.
- On **Text Speed**, use the same controls for **1×**, **2×**, **4×** or **Instant**. Confirm
  without adjusting to toggle Instant on or off. You can also change **Gameplay → Message Speed**.
  At 1× the game uses its own text speed.
- Assign **Save to Card** (`card_save`) to any radial wedge to open the game's card picker. Stand
  still in a normal field with menu access. The game asks for the destination and confirms writes.
  Battles, cutscenes, the world map and transitions can block this command.
- On **Save State** and **Load State**, the same controls change the quick slot. All other actions
  leave the slot alone.

<!-- BEGIN GENERATED:controls -->

| action             | keyboard        | gamepad                           |
| ------------------ | --------------- | --------------------------------- |
| up                 | Up              | dpad_up, left_stick_up            |
| down               | Down            | dpad_down, left_stick_down        |
| left               | Left            | dpad_left, left_stick_left        |
| right              | Right           | dpad_right, left_stick_right      |
| cross              | Z               | south                             |
| circle             | X               | east                              |
| square             | A               | west                              |
| triangle           | S               | north                             |
| l1                 | Q               | left_shoulder, right_stick_left   |
| r1                 | W               | right_shoulder, right_stick_right |
| l2                 | 1               | left_trigger                      |
| r2                 | 2               | right_trigger                     |
| l3                 | 3               | left_stick                        |
| r3                 | 4               | right_stick                       |
| start              | Return          | start                             |
| select             | Backspace       | back                              |
| menu               | Escape          | left_stick+right_stick            |
| help               | F1              | back+start                        |
| radial             | G               | right_stick                       |
| fast_forward       | Tab             | (none)                            |
| quick_save         | F5              | (none)                            |
| quick_load         | F7              | (none)                            |
| prev_slot          | F2              | (none)                            |
| next_slot          | F3              | (none)                            |
| rewind             | F4              | (none)                            |
| fullscreen         | F11, Alt+Return | (none)                            |
| screenshot         | F12             | (none)                            |
| pause              | P               | (none)                            |
| soft_reset         | Ctrl+R          | (none)                            |
| fast_forward_cycle | Shift+Tab       | (none)                            |
| metrics_hud        | F8              | (none)                            |
| fast_forward_hold  | (none)          | left_stick                        |
| pocket_guide       | F6              | back+north                        |

<!-- END GENERATED:controls -->

Quick save, quick load and rewind bindings are available only in developer builds with
`-DBOF3_SAVE_STATES=ON`.

## Display and widescreen

Use **Display → Widescreen → Auto** so the port picks the best ratio for the window. Fixed ratios
such as **16:10** leave borders on wider monitors. The **Fullscreen** switch controls the window
itself.

For crisp sprites, start with **Vanilla** or **Enhanced**; **Enhanced** adds 2x MMPX textures and
Pixel Art AA output. **MSAA 2x** smooths geometry. Leave **Post AA** off to keep text crisp, or use
**SMAA** for softer edges across the game image. Developer mode exposes the extra filters and an
existing profile that selects one keeps that setting and shows its full list.

Select **Display → Look Preset** or set `look_preset` under `[display]`.

| Preset         | TOML value   | Rendering                                                                                                                                                              |
| -------------- | ------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Vanilla**    | `vanilla`    | Original 1x rendering, console pixel aspect ratio, nearest sampling, PS1 color, and scene effects off.                                                                 |
| **Enhanced**   | `enhanced`   | Automatic resolution, 2x MSAA, 2x MMPX textures, Pixel Art AA output, FXAA, 24-bit color, FMV chroma smoothing, and Smart texture policy.                              |
| **Smooth**     | `smooth`     | 4x rendering, 2x MMPX textures with Sharp Bilinear sampling, Lanczos output, SMAA, debanding, 24-bit color, and FMV chroma smoothing.                                  |
| **Steam Deck** | `steam_deck` | 2x rendering, 2x MMPX textures, Pixel Art AA output, FXAA, 24-bit color, FMV chroma smoothing, and Smart texture policy.                                               |
| **Modern HD**  | `modern_hd`  | 4x rendering, 2x MMPX textures with Pixel Art AA sampling and output, FXAA, debanding, 24-bit color, FMV chroma smoothing, Smart texture policy, and motion smoothing. |
| **Custom**     | `custom`     | Manual settings that do not match a preset.                                                                                                                            |

Every look preset selects **Widescreen → Auto**; Auto measures the drawable safe area and picks the
best horizontal extension (up to 368 columns per side, covering 21:9, 32:10, 32:9 super-ultrawide,
and up to 4:1 including Console PAR) for the current display and aspect. Presets only change video
settings. Manage optional packs separately in **Gameplay → Mods**. Only the preset names above are
valid; other values are rejected.

For one run, use `--set video.look_preset=modern_hd` or write `look_preset` under `[display]`.
**Custom** indicates manual settings.

- **Render Resolution** (`internal_res` under `[display.resolution]`) selects a fixed internal 3D
  scale from 1x through 8x, or `0` (**Auto (Match Display)**) to match the display height cleanly
  (4x on 800p, 5x on 1080p, 6x on 1440p, 8x on 4K; exact integer floor when paired with Integer
  scaling).
- **Viewport (Widescreen)** (`widescreen` under `[display.resolution]`) renders extra horizontal
  world geometry for a true wider field of view rather than stretching. **Auto (Match Display)**
  picks the best ratio for the drawable aspect (expanding integer pixel columns cleanly under
  Integer scaling); fixed ratios (`16_10`, `16_9`, `21_9`, `32_9`) keep their extent across
  displays, and **Off (4:3)** uses the original bounds. The horizontal extension is capped at 368
  columns per side (plus a 48-column render overdraw guardband per side for diagonal and vertical
  camera rotation). Resizing, switching monitors, or toggling fullscreen takes effect after the
  current frame.
- **Screen Scaling** (`aspect` under `[display.resolution]`) controls how the rendered frame fits
  the window: **Fit** (`fit`), **Fit (CRT 4:3)** (`fit_crt`), **Integer** (`integer`), **Fill
  (Zoom)** (`zoom_fill`), and **Stretch** (`stretch`).
- **VSync** (`vsync = "auto" | "off" | "on"` under `[display]`, default `auto`) keeps driver VSync
  active on matching 60 Hz displays and on high-refresh displays (90/120/144/180/240 Hz) when
  **Motion Smoothing** is `smooth` or `fluid`, engaging Harmonic VSync Lock on 60/90/120/150/180/240
  Hz displays for zero phase-walk stutter.
- **Frame Limit**
  (`frame_limit = "vsync" | "adaptive" | "30" | "60" | "90" | "120" | "144" | "240" | "unlimited"`
  under `[display]`, default `vsync`, CLI `--frame-limit MODE`) caps presentation rate without
  changing game speed. Follow VSync leaves pacing to hardware VSync (with harmonic lock on
  60/90/120/150/180/240 Hz displays) and uses adaptive software pacing when the display refresh
  differs. Adaptive matches the detected display refresh. Explicit limits present at the target
  interval when work is due and can present interpolated frames while idle. Unlimited skips
  host-only frames unless motion interpolation is active; the game still advances at its console
  rate and the driver or display can limit output.
- **Display → Rendering & Textures → Decoupled Render** (`decoupled_render = false | true` under
  `[display]`, CLI `--decoupled-render`) renders and presents frames at the configured **Frame
  Limit** or display refresh rate independently of **Motion Smoothing**. With **Motion Smoothing**
  set to **Off** or **Standard**, fractional motion alpha stays disabled (`0.0`); with **Smooth** or
  **Fluid**, live fractional alpha remains active. PS1 simulation speed stays at 1x console timing,
  and `--vanilla` forces this setting off.
- **Display → Rendering & Textures → Motion Smoothing**
  (`motion_interpolation = "off" | "standard" | "smooth" | "fluid"` under `[display.rendering]`)
  interpolates compatible 3D field geometry and camera motion before projection (using quaternion
  SLERP and discontinuity epochs at cuts) for 60 Hz through 360+ Hz and VRR displays while keeping
  2D HUD crisp and game timing unchanged. See
  [motion-smoothing-architecture.md](motion-smoothing-architecture.md).

Original and Classic builds retain retail game rendering. On Android, **Auto** renderer selection
tries **Vulkan -> Hardware OpenGL ES -> Software** (builds configure `SDL_OPENGLES ON` for the
OpenGL ES fallback path); console and mobile support otherwise depends on the available platform
backend. Use `--vanilla` for the separate console-fidelity launch mode.

## Atmosphere and lighting

Open **Display → Atmosphere → Scene Preset** on Vulkan. Try **2D HD** or **2D HD+** at a campfire or
in battle, then switch to **Vanilla** on the same scene. Vanilla disables every scene effect and
keeps the three slider positions. All effects start off. Software rendering and `--vanilla` skip
them.

Default builds expose **Vanilla**, **Crisp HD**, **2D HD** and **2D HD+**. **Crisp HD** adds
low-overhead local lighting, contact shadows and surface detail. **2D HD** adds low lighting, soft
shadows, ambient occlusion, environmental light and surface detail with the original palette and no
water effects. **2D HD+** uses high lighting and soft shadows with the same ambience and original
palette. Only the exposed scene names are valid; other values are rejected. Changing a control shows
**Custom** when the result differs from the presets. Your profile saves the individual controls
independently of the existing display look preset.

Expand a group to fine-tune the scene.

- **Lighting** spreads color from local light sources such as the campfire, lamps, crystals and
  battle effects. High samples more directions. Adjust Light Intensity and Light Reach, or turn on
  Light Shafts and Rim Lighting to catch bright edges on sprites.
- **Shadows** projects soft shadows from anchored sprites, walls and models. Nearby lights and the
  outdoor clock can change the direction. Adjust Shadow Strength and use Ambient Occlusion for
  contact shading.
- **Time & Weather** offers Dawn, Noon, Dusk, Night and continuous cycles of about 5 or 20 minutes
  at normal speed. The clock follows game frames. It leaves story time and saves alone. Choose
  fireflies, rain, snow or drifting leaves. Add mist, moving clouds, dappled sun or ambient
  particles. Outdoor effects apply to recognized exteriors, world maps and outdoor battles.
  Interiors and scripted camp lighting keep their own time of day.
- **Color & Surfaces** offers Amber, Cool, Rich Color and Pastel grades, gentle sharpening of
  scenery, walking particles and water effects. Fishing areas can show ripples, highlights and short
  sprite reflections on blue-green surfaces.

For a moving sky with the Remastered settings, apply the preset first and then the clock override.

```sh
bof3-enhanced --set video.scene_preset=hd2d_plus --set video.day_night_cycle=slow
```

Lighting uses visible pixels, draw order and the game's actor and surface tags. A painted light
needs an identifiable source. Thin walls, screen edges, translucent effects and surfaces without
tags can produce incomplete shadows. Water detection can pick up other blue-green surfaces. Map
labels and UI draws mask the effects, which can leave a narrow unshaded margin around text.

In developer builds with save states enabled, snapshots captured with effects active include the
current light masks and pending actor tags. Older snapshots and different viewport widths rebuild
them as the game redraws each page. Memory card saves and the original game clock are unchanged.

## Selective Glow palette

Enhanced can restrict Selective Glow to colors you choose. This example selects lavender and gold.
Set `display_effect` under `[display.filters]` and add `glow_colors` under `[display.atmosphere]`.
Only the canonical keys are accepted.

```toml
[display.filters]
display_effect = "selective_glow"

[display.atmosphere]
glow_colors = [0xC073FF, 0xFFE593]
```

Choose one to four RGB colors in `0xRRGGBB` form. Similar colors get a softer glow. The effect
selects displayed pixels by color across objects, textures, and movies. Removing `colors`, leaving
it empty or supplying invalid colors restores the usual brightness-based glow. Set `display_effect`
to `"off"` to disable the effect.

## Saves and the overlay

| File                                               | Location                                                                                |
| -------------------------------------------------- | --------------------------------------------------------------------------------------- |
| Memory cards (`card1.mcr`, `card2.mcr`)            | The saves folder. These are raw PlayStation card images.                                |
| Manual states (`slot_1.b3s` through `slot_10.b3s`) | `states/` under the saves folder (developer builds with `-DBOF3_SAVE_STATES=ON` only).  |
| Screenshots (PNG, **F12**)                         | `screenshots/` under the saves folder, or under the executable folder in portable mode. |

The saves folder is `saves/` under the settings folder unless set through `BOF3_SAVE_DIR`. Use
memory cards to carry progress between builds. In developer builds with save states enabled, a saved
state depends on the executable that created it. New snapshots include gameplay rules. Match the CD
loading mode, message speed, game fixes, cheats, script mods and seed before loading. Video, audio
output, theme and controller preferences can differ. The saved RNG mode and stream return on load.
Keep the sibling `.mods` file for the manual slot's full mod selection. Older untagged files still
use the existing compatibility checks.

## Configuration files

`bof3.toml` lives in your user settings folder. To keep it next to `bof3-enhanced`, put
`portable.txt` or `bof3.toml` next to the executable. Use `--config PATH` to select another file.
`schema_version = 1` (or `schema = 1`) is required; each setting key is optional. An unreadable,
old-version, unknown or invalid file is atomically replaced with freshly generated canonical
defaults. Command-line overrides win for the run, and the port saves changes made in the overlay,
the window size, and a disc you pick. Run `bof3-enhanced --doctor` to see the config path and saves
folder that the port chose.

`--vanilla` starts with console-fidelity settings and disables config-file loading. It disables
cheats, fast-forward, intro fade, and save-state features. Memory cards stay in memory unless
`BOF3_SAVE_DIR` names a folder. Switches given after `--vanilla` still apply.

`bof3-launcher` reads `[system.updates]` and `[system.content]` from the same file before starting
the game. `[system.updates]` controls the release source (`channel`, `target`, `repository`,
`feed_url`, `download_base`, `allow_custom_source`, `skip_version`) and the startup prompt
(`prompt_enabled`, `auto_apply`, `show_changelog`, `prompt_timeout_seconds`,
`check_frequency_hours`). `[system.content]` controls registered upstream content (`enabled`,
`manifest_url`, `manifest_file`, `allow_custom_source`, `auto_update`). In-game **System → Updates**
edits the same settings for the next launcher start. Custom HTTPS sources require explicit
`allow_custom_source = true`; URL validation, size checks and SHA-256 verification still apply.
[Updates and mods](updates.md) documents the manifest schema and launcher command-line overrides.

## Command line

Run `bof3-enhanced --help-all` for the full flag list, including disc paths, config overrides,
video, logging, and headless options.

For example, export slot 1 as TOML, then import it into slot 1 of another card. The export can also
use `--format json`.

```sh
bof3-enhanced --save-export card1.mcr slot1.toml --slot 1 --format toml
bof3-enhanced --save-import other-card.mcr slot1.toml --slot 1
```

## First run

If the port cannot find a disc, drop a USA `.cue`, raw `.bin` track, or extracted disc folder onto
the disc prompt. Press **Enter** to browse for an image or **F** to select a folder. If the prompt
reports another region, choose a USA image or folder with serial `SLUS-00422`. The port saves the
accepted path under `[disc] path`. **Escape** or closing the window quits. Headless runs report disc
problems in the log.

## The log

The port logs to the terminal and tries to write `bof3.log` beside the executable first. If that
folder is unavailable, it tries the user settings folder. The previous run is kept as
`bof3.previous.log`. Use `--log-file PATH` to choose another location.

```text
12:04:07.312  WARN  audio   device lost, reopening "Speakers"
```

**Info** shows startup milestones. Set **Debug** for more detail. `NO_COLOR` turns off terminal
colors. Repeated events use a `last message repeated N times` line. SDL and PsyZ share the log. Runs
without a window (`--headless`, `--seed`, `--input`, `--dump-vram`) write a log file only when you
supply `--log-file`.

## TOML reference

These are the default settings and supported keys. Copy only the sections and values you want to
change.

<!-- BEGIN GENERATED:settings -->

```toml
[display]
look_preset = "vanilla"  # Curated visual preset (vanilla, enhanced, smooth, steam_deck, modern_hd, or custom)
vsync = "off"  # Vertical sync (auto, off, or on). Auto matches the display refresh; On forces driver vsync.
frame_limit = "vsync"  # Presentation frame cap (vsync, adaptive, 30-240, or unlimited). Does not change game speed; driver VSync or the display can still limit frames.
decoupled_render = false  # Render and present frames at the frame limit or display refresh rate independently of Motion Smoothing (keeps PS1 simulation speed unchanged)
battle_occlusion_reveal = "silhouette"  # Reveal battle combatants behind foreground pillars, trees, or walls (off, silhouette, or translucent).
opening_movie = "auto"  # Choose the opening movie tier when an optional 60fps pack is installed via Browse Mods; falls back to the disc movie otherwise

[display.window]
width = 0  # Saved window width in pixels
height = 0  # Saved window height in pixels
fullscreen = false  # Borderless fullscreen window

[display.resolution]
internal_res = 1  # Internal 3D render scale (1x-8x or 0/Auto: 4x on 800p, 5x on 1080p, 6x on 1440p, 8x on 4K)
aspect = "fit"  # Screen scaling: fit, fit_crt (CRT 4:3), integer, zoom_fill (Fill Zoom), or stretch
widescreen = "auto"  # Viewport width: renders extra horizontal world geometry (off, auto, 16_10, 16_9, 21_9, 32_9)

[display.rendering]
texture_filter = "nearest"  # Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, sharp_bilinear, or pixel_art_aa)
texture_scale = "off"  # Upscale sprites and textures with MMPX (off, 2x, 4x, 8x, or 16x)
aa = "off"  # Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)
texture_policy = "all"  # Which textures filtering and scaling apply to (smart, all, polys_only, or sprites_only)
precise_geometry = false  # Keep fractional vertex positions and perspective-correct textures above 1x.
motion_interpolation = "off"  # Smooth compatible field geometry between 30 Hz frames (off, standard, smooth, or fluid). Uses original poses at cuts and keeps game timing.

[display.filters]
output_filter = "nearest"  # Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, lanczos, cas, or fsr1)
post_aa = "off"  # Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the display effect
display_effect = "off"  # Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, ntsc_crt, ntsc_crt_heavy, selective_glow, or cool_shadows)

[display.color]
dither = "auto"  # PS1 15-bit dithering mode (auto, off, on, or deband)
color_24bit = false  # 24-bit color output instead of 15-bit PS1 RGB555
chroma_smooth = false  # Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail
hdr = "off"  # Negotiate scRGB or HDR10 PQ swapchain output with automatic SDR fallback.
hdr_peak_nits = 1000  # Target display peak luminance in nits (200 to 4000).
hdr_paper_white_nits = 200  # Reference white luminance for isolated GameUI and SDR surfaces (80 to 500).
tonemap = "none"  # Tone mapping curve applied before swapchain encoding (none, reinhard, aces, agx).

[display.hud]
metrics_hud = "off"  # Performance HUD layout (off, simple, or detailed)
hud_opacity = 45  # HUD background opacity percent
hud_corner = "top_left"  # Corner for the performance HUD
input_display = false  # On-screen controller input overlay
info_panel = false  # Enemy HP, steal and drop in battle; encounter steps and desert water on the field
ui_font = "game"  # Font used for Enhanced menus and localized text (game matches the disc skin with BOF3 pixel fallback, pixel uses the built-in BOF3 bitmap font everywhere, modern uses Inter or a custom TTF/OTF override, game_hq uses 2x smoothed BOF3 glyphs)

[display.accessibility]
flash_reduction = false  # Soften full-screen white flashes

[display.atmosphere]
scene_preset = "vanilla"  # Curated lighting and atmosphere preset (Vanilla, Crisp HD, 2D HD, 2D HD+, Modernized HD-2D & Battle as modern_hd2d, Experimental Remaster++ as experimental_remaster, or Custom). Vanilla switches every effect off.
day_night_cycle = "off"  # Outdoor lighting follows game time or stays at your chosen hour.
weather = "off"  # Choose an outdoor effect for woods, roads and fishing areas.
color_grade = "off"  # Change the world palette while preserving the original interface.
mist = false  # Add thin bands of moving mist outdoors.
scene_detail = false  # Bring out fine texture on terrain and architecture.
radiance_cascades = "off"  # Local lighting from field and battle effects on Vulkan (off, low, high)
soft_shadows = "off"  # Soft shadows from actors, walls and models on Vulkan (off, low, high)
light_intensity = 65  # Brightness of colored light and shafts
light_reach = 80  # Distance traveled by light from fires and spells
shadow_strength = 80  # Darkness of projected sprite shadows
ambient_occlusion = false  # Shade creases and ground near sprites using screen-space coverage
rim_lighting = false  # Catch light on exposed edges of nearby sprites
light_shafts = false  # Draw short rays through gaps around bright light sources
ambient_particles = false  # Add drifting dust, leaves and sparks in selected areas
environment_light = false  # Animate cloud shadows and dappled light outdoors
area_atmospheres = false  # Apply built-in per-area lighting, weather, and fog presets (mod overrides still apply)
water_effects = false  # Add ripples, reflections and caustics in fishing areas
footstep_particles = false  # Kick up leaves or dust while walking in selected areas
pbr_shading = "off"  # Cook-Torrance GGX PBR shading with warm gouache key, cool wash shadows, sepia-ink preservation, and multi-scale normals (off, subtle, balanced, strong)
shadow_maps = "off"  # 2.5D depth and point-light contact-hardening shadow maps (off, subtle, balanced, strong)
combat_particles = "off"  # Reactive particle bursts for all attacks, spells, Dragon shifts, buffs, level-ups, and field cues (off, subtle, balanced, strong)
status_aura_fx = "off"  # Subtle sustained auras, shimmers, and light beams around buffed, afflicted, Dragon, or Weretiger combatants (off, subtle, balanced, strong)
battle_modern_fx = "off"  # Active turn pools, target focus rings, spell contrast focus, shockwaves, and reactive glimmers in battle (off, subtle, balanced, strong)
experimental_pbr_mode = "off"  # Alternative experimental PBR path with BoF3 Chrysm mineral interference and Yoshikawa gouache cel-metals (off, anisotropic_cel, chrysm_iridescence, hybrid_plus)
experimental_shadow_mode = "off"  # Alternative experimental cerulean sky-wash shadow and emitter volumetric path (off, raymarch_umbra, emitter_volumetrics, hybrid_plus)
experimental_spell_aura_mode = "off"  # Alternative experimental spell prism and 8-fold Dragon crest halo path with archetype-aware beams (off, elemental_prism, halo_ribbons, hybrid_plus)
yoshikawa_style = "off"  # Apply Tatsuya Yoshikawa sepia-ink preservation, warm gouache midtone richness, cool cerulean watercolor shadow wash, and painted spell harmony where applicable (off, subtle, balanced, strong)

[audio.volume]
volume = 1.0  # Master output volume
music_volume = 1.0  # Music (BGM / XA) volume
sfx_volume = 1.0  # Sound effects volume
muted = false  # Silence all audio output

[audio.output]
latency = "balanced"  # Audio output latency target (clamped to a safe minimum for the device)
low_pass = false  # Gentle analog-style low-pass filter on audio output
character = "off"  # Warm softens treble, Clear brings out detail (off, warm, or clear)
voice_interpolation = "gaussian"  # SPU voice resampling filter (gaussian, cubic_hermite, or sinc8)
mix_quality = "hardware16"  # Internal SPU mixer precision (hardware16 or studio_float32)
stereo_width = 1.0  # Stereo imaging width for Studio Float32 mixing (0.0 mono, 1.0 natural, 1.5 wide)
device = ""  # Audio playback device name (empty uses system default)

[audio.behavior]
mute_output = false  # Mute system audio output while still running the SPU mixer and --audio-out ([audio] mute_output)
mute_on_focus_loss = false  # Mute audio when the window loses focus
pause_on_focus_loss = false  # Pause simulation when the window loses focus
fast_forward_audio = "time_stretch"  # Audio while fast-forwarding: time stretch keeps pitch, pitch shift follows speed, mute fades to silence

[gameplay.speed]
fast_forward_speed = 4  # Fast-forward speed multiplier (0 for uncapped, or 1-100 exact; quick presets: 2, 3, 4, 8, 16, 32, 0)
fast_forward_mode = "hold"  # Fast-forward activation mode (hold or toggle)
fast_cd_load = false  # Accelerate non-streaming CD loads within the game's sector buffer limit ([qol] fast_cd_load)
battle_fast_forward = false  # Speed up simulation automatically while in battle
loading_turbo = false  # Speed up area and battle loading screens automatically
asset_cache = true  # Cache decompressed EMI/VFS entries in a bounded LRU with background prefetch
async_texture_decode = true  # Decode mod replacement textures off-thread into a bounded LRU cache

[gameplay.qol]
master_alert = false  # Show a notice when a party member can learn a skill from their master
fast_run = false  # Run faster on the field and world map using the configured Fast Run speed
fast_run_speed = 150  # Field walking and running speed (10%-1000%, default 150%; exact harmonic cadence)
desert_compass = false  # Show live compass heading, Oasis direction, and route hint in the Desert of Death
fairy_speed = 1  # Fairy Village progression ticks per battle (0-1000x; 0 = off, 1x is retail)
mode_preset = "off"  # Curated gameplay preset (off, balanced, dynamic, challenge, overdrive, or custom)
always_run = false  # Keep the game's auto-run option switched on
always_sort = false  # Keep inventory and ability lists sorted in the last chosen order
message_speed = "1"  # Dialogue reveal speed (0/instant, or 1-64x; quick presets: 1, 2, 4, instant)
intro_fade = false  # Smoothly fade in the first frame on launch
skip_logo = false  # Skip the startup publisher logo movie
quick_title = true  # Shorten the loading pause after the logo without skipping the movie
title_settings_shortcut = true  # Offer a shortcut to Enhanced settings on the title screen

[gameplay.fixes]
fix_desert_notes = false  # Correct two wrong turns in the written desert route
fix_item_rollback = false  # Preserve gear when cancelling a queued battle item after changing equipment

[cheats.rewards]
leveling_speed = 150  # Global EXP multiplier for all rewards (-10000% to +10000%, default 150%; <=0% = none, 100% is retail)
zenny_multiplier = 1  # Battle zenny reward multiplier (-1000 to +1000x; <=0 = none)
drop_rate_multiplier = 1  # Battle item drop rate multiplier (-1000 to +1000x; <=0 = none)
item_multiplier = 1  # Multiplier applied to received item quantities (-1000 to +1000x; <=0 = none)
bench_exp_percent = 0  # Share of battle EXP that benched party members earn (-10000% to +10000%)

[cheats.battle]
uncapped_damage = false  # Raise damage (9999 -> 32767), battle stat (999 -> 32767), and enemy level (999 -> 9999) limits via HOOK_CAP
escape_rate_mode = "retail"  # Escape success (retail, 2x, guaranteed, smart pity outside boss battles)
escape_rate_percent = 100  # Fine multiplier for flee odds (0% blocks escaping, 100% default, up to 1000%)
post_battle_recovery = "off"  # After a fight (all party members): cleanse, revive, revive + cleanse, or full restore
battle_regen_percent = 0  # End-of-round HP/AP regen or drain for party and enemies (-5000% to +5000%, 0% off; HP 2% + soft-capped DEF, AP 1.5% + soft-capped INT, non-lethal drain, party +10% edge, Peco extra +10%)
ap_cost_percent = 100  # Ability AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
dragon_ap_percent = 100  # Dragon transformation AP cost in percent of retail (-10000% to +10000%, default 100%; <=0% free, 255 AP cap)
rng = "original"  # Original (PS1), Modern (Fair), Lucky (Generous), or Modern (Unbiased)

[cheats.scaling]
scaling_curve = "off"  # Progression curve for combat and level scaling (5 curves: off, balanced, dynamic, challenge, overdrive)
dragon_trial = 0  # Diablo-style Dragon Tier (0 = off, 1-10 = Dragon Tier I through X)
dragon_trial_director = "off"  # AI Director mode adapting Dragon Tier around your baseline (off, gentle, standard, aggressive)
max_level = 99  # Maximum reachable party level (99 retail, up to 255 unlocked with extended growth and caps)
magic_int_scaling = 0  # Scale offensive magic and dragon damage for party and enemies with Intelligence (-5000% to +5000%, 0% off; party +10% edge)
healing_int_scaling = 0  # Scale HP healing (and Heal vs undead) for party and enemies with soft-capped Intelligence (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)
skill_pwr_scaling = 0  # Scale physical attacks, skills and breath for party and enemies with soft-capped Power+Agility/2 (-5000% to +5000%, 0% off; uncapped curve, party +10% edge)
crit_agi_scaling = 0  # Adjust critical and reprisal chance with soft-capped Agility for party and enemies (-5000% to +5000%, 0% off; clamped 0-100%, party +10% edge)
turn_speed_scaling = 0  # Scale turn-order priority for party and enemies with soft-capped Agility (-5000% to +5000%, 0% off; s16 max 32767, party +10% edge)
monster_level_scaling = "off"  # Scale area enemies up or down to a party-level band or custom offset/target (off, under -2, close -1, equal, over +2, hard +4, custom); off by default in all presets so Dragon Trial is the primary difficulty knob
monster_level_offset = -1  # Relative enemy level offset from party average (-9999 to +9999; editing switches preset to custom when scaling is active)
monster_level_target = 0  # Fixed enemy target level (0 = use offset, 1-9999 = force exact level; switches preset to custom when scaling is active)

[cheats.skills]
master_learn_all = false  # A master teaches every skill a member qualifies for in one talk, one message each
free_skill_notes = false  # Allow transferring skills in camp without spending Skill Ink
learn_rate_mode = "retail"  # Chance to learn an enemy skill (retail, smooth pity, 2x, guaranteed, fast pity)
learn_rate_percent = 100  # Fine multiplier for Examine skill learn odds (0% blocks learning, 100% default, up to 10000%)
steal_rate_mode = "retail"  # Steal success (retail, pity per miss, 2x, 3x, guaranteed)
steal_rate_percent = 100  # Fine multiplier for Steal and Pilfer odds (0% blocks, 100% default, up to 10000%)
master_penalty_mode = "retail"  # Negative master level-up modifiers (retail, half, none)
master_level_mode = "retail"  # Levels needed per master lesson (retail, half, one)

[cheats.exploration]
no_random_encounters = false  # Disable random battles on the field and world map
encounter_rate = 100  # Random battle frequency in percent of retail (-10000% to +10000%, default 100%; <=0% off)
field_step_regen = "light"  # HP and AP regen/drain preset while walking (off, light 50%, medium 100%, strong 200%, custom)
field_step_regen_percent = 50  # Exact HP and AP regen/drain rate while walking (-5000% drain to +5000% regen; non-lethal HP floor 1, AP floor 0)
shop_buy_percent = 100  # Shop buying price multiplier (-10000% to +10000%, default 100%; <=0% = free)
shop_sell_percent = 100  # Shop selling price multiplier (-10000% to +10000%, default 100%; <=0% = 0 sell)
desert_water_mode = "retail"  # Water drain in the desert (retail, half, none)

[cheats.minigames]
fish_multiplier = 1  # Multiplier applied to caught fish quantities (-1000 to +1000x; <=0 = none, 99 stack)
keep_fishing_lure = false  # Keep your equipped lure if the fishing line snaps
fishing_tension_mode = "retail"  # Line tension before it snaps (retail, forgiving, relaxed, no snap)

[cheats.level_lock]
level_lock = 0  # Per-character EXP lock bitmask (0 = none, 255 = all characters)

[controls.options]
vibration_strength = 0  # Master controller vibration strength (0 disables)
vibration_combat = true  # Vibrate on hits, crits, spells, status, and battle outcomes
vibration_field = true  # Vibrate on chests, encounters, floor hazards, fishing, and minigames
vibration_ui = true  # Subtle controller ticks for menu cursors, confirms, errors, and saves
screen_shake = 0  # Subtle visual micro-shake on heavy impacts (0 disables)
turbo_confirm = false  # Rapid-fire confirm button while held

[controls.prompts]
glyph_style = "auto"  # Button icons in prompts. Auto matches the connected controller.

[controls.radial]
slot_1 = "card_save"  # Command assigned to radial menu wedge 1 (North)
slot_2 = "screenshot"  # Command assigned to radial menu wedge 2 (North-East)
slot_3 = "pause"  # Command assigned to radial menu wedge 3 (South-East)
slot_4 = "fast_forward"  # Command assigned to radial menu wedge 4 (South)
slot_5 = "fast_story"  # Command assigned to radial menu wedge 5 (South-West)
slot_6 = "menu"  # Command assigned to radial menu wedge 6 (North-West)

[controls.touch]
touch_opacity = 65  # Opacity of on-screen virtual touch controls (15%-100%)
touch_scale = 100  # Size multiplier for on-screen virtual touch controls (75%-135%)
touch_layout = "standard"  # Spacing preset for on-screen touch controls (Compact, Standard, Spread)
touch_stick_mode = "dpad"  # Switch between 8-way virtual D-Pad and Analog Stick
touch_haptics = true  # Short tactile pulse when pressing on-screen virtual controls

[mods]
allow_native_mods = false  # Allow unsandboxed native code (.so/.dll) mod plugins to load
catalog_urls = []  # Extra HTTPS mod catalog URLs as a TOML array, in addition to the official catalog

[achievements]
enabled = false  # Enable RetroAchievements integration using a saved local token
hardcore = false  # Enforce Hardcore integrity rules (locks cheats, rewind, save-state load, and Dev Room)
notifications = true  # Show HUD toast notifications for sign-in, game load, and achievement unlocks
username = ""  # RetroAchievements display username (tokens stay in a private 0600 credentials file, never in bof3.toml)

[system.updates]
check_automatically = true  # Check the update feed before the startup movie without blocking startup or play
channel = "stable"  # Release channel: stable (latest release) or prerelease (newest release)
target = "auto"  # Release target triple; auto matches this platform
repository = "raulcorreia7/bof3-enhanced"  # GitHub owner/repository for the default feed and download base
feed_url = ""  # Release API JSON URL; empty uses the official GitHub feed for the repository
download_base = ""  # Release asset URL prefix ending with /; empty uses the official GitHub URL
allow_custom_source = false  # Explicitly allow HTTPS update sources outside the official GitHub repository
prompt_enabled = true  # Ask before applying available game or registered content updates at startup
auto_apply = false  # Install available updates at startup without asking
show_changelog = true  # Show release notes in the startup update prompt
prompt_timeout_seconds = 10  # Seconds before continuing with the current game when no choice is made; 0 waits forever
check_frequency_hours = 0  # Minimum hours between automatic update checks; 0 checks every startup
skip_version = ""  # Release version skipped by automatic update prompts

[system.content]
enabled = true  # Check the registered content manifest before startup
manifest_url = ""  # HTTPS URL of the registered content manifest; empty uses bundled content-registry.toml
manifest_file = ""  # Local registered content manifest path; requires content.allow_custom_source = true
allow_custom_source = false  # Allow HTTPS content URLs outside the official release allowlist and local manifests
auto_update = false  # Install available registered content updates at startup without asking when no game update is pending

[system.log]
level = "info"  # Log error, warn, info or debug and above (default: info; [log] level in the file)
channels = ""  # Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)

[system.developer]
debug_vram = false  # Show the full 1024x512 PS1 VRAM
developer_mode = false  # Reveal the Developer tab and enable the debug console

[saves]
card1 = "card1.mcr"  # Memory card image file name for Slot 1
card2 = "card2.mcr"  # Memory card image file name for Slot 2

[disc]
path = ""  # The same, as a switch
```

<!-- END GENERATED:settings -->
