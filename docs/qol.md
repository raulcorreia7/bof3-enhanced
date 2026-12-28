# Quality-of-life and balance options

Breath of Fire III Enhanced includes optional pacing, difficulty, and convenience features that can
be toggled individually or through curated presets. None of them modify your disc image, and
`--vanilla` turns every single one off for retail PlayStation 1 rules.

For exact TOML keys and CLI flags, see [Settings and controls](settings.md). For scaling formulas
and simulator data, see [Scaling and balance](scaling-balance.md).

[Vanilla mode](#vanilla-mode) · [Mode presets](#mode-presets) ·
[Speed and pacing](#speed-and-pacing) · [Saves and rewind](#saves-and-rewind) ·
[Scaling and difficulty](#scaling-and-difficulty) · [Enemy action tickets](#enemy-action-tickets) ·
[Party, field, and world](#party-field-and-world)

## Vanilla mode

Run `bof3-enhanced --vanilla` (or choose **Look Preset: Vanilla** and **Mode Preset: Off**) for
faithful PS1 behavior:

- Disables `bof3.toml` loading, mods, cheats, fast-forward, Enemy Action Tickets, and visual
  enhancements.
- Locks 1x internal resolution, nearest sampling, 15-bit color with hardware dithering, 59.826 Hz
  NTSC pacing, modelled 1x/2x CD timing, and original PS1 RNG.
- Keeps memory cards in RAM unless you pass `--save-dir DIR`.

## Mode presets

Under **Gameplay -> Mode Preset** (`--difficulty NAME`), pick a starting bundle or customize
individual toggles:

- **Off:** Retail PS1 rules, original RNG, 1x message speed, no scaling, and all assists off.
- **Balanced:** Smooth modern RNG, 2x message speed, fast CD loads, 125% run speed, light recovery,
  halved master penalties, Balanced scaling curve, and Dragon Trial off.
- **Dynamic:** Balanced QoL plus Dynamic stat scaling, 10% spell crits, Dragon Tier II, Standard AI
  Director, tiered bosses, and adaptive enemy packs.
- **Challenge:** Unbiased modern RNG, no free recovery, retail rewards, Challenge scaling curve,
  Dragon Tier V, and Aggressive AI Director.
- **Overdrive:** High-powered scaling (150% stat scaling, 15% spell crits, reduced AP and Dragon AP
  costs), Dragon Tier IV, and Standard AI Director.
- **Custom:** Automatically shown whenever you tweak individual toggles beyond a preset.

Note that **Leveling Speed** (`cheats.rewards.leveling_speed`, default `150%`) is independent of
mode presets so you can adjust grind pace separately (`100%` is retail). Only `--vanilla` and
RetroAchievements Hardcore lock it to `100%`.

## Speed and pacing

- **Fast-Forward:** Hold **L3** or press **Tab** (`Shift+Tab` cycles speeds) to run at 2x-32x,
  custom 1-100x, or uncapped (`0`). Switch between hold and toggle modes, or enable **Battle
  Fast-Forward** to speed up combat automatically. Fast-forward audio can time-stretch (keeps
  pitch), pitch-shift, or mute.
- **Fast Run and Always Run:** **Always Run** keeps the game's built-in run toggle on. **Fast Run**
  multiplies field and world-map running speed (default `150%`, configurable `10%`-`1000%`) while
  leaving walking speed unchanged.
- **Message Speed:** Speeds up dialogue reveal (`1x`, `2x`, `4x`, up to `64x`, or `Instant`).
  Pressing confirm while a box is revealing completes the current page without skipping the next
  one.
- **Loading speed:** **Fast CD Loading** speeds up non-streaming disc reads without changing XA or
  movie timing. **Fast Loading Turbo** batches VBlanks during pure area/menu loads. **Skip Logo
  Movie** and **Faster Title Load** shorten startup.

## Saves and rewind

- **Memory cards (all builds):** Standard 128 KB `.mcr` files (`card1.mcr`, `card2.mcr`) compatible
  with emulators and `bof3-classic`. **Play -> Save to Card** opens the save picker on the field, or
  queues it for the next safe field frame if triggered during a battle, cutscene, or world map.
- **Save states and rewind (developer builds only):** Release builds compile save states, rewind,
  suspend-on-quit, and crash backups out (`-DBOF3_SAVE_STATES=OFF`). Developer builds with
  `-DBOF3_SAVE_STATES=ON` enable 10 manual slots (`F5`/`F7`, `F2`/`F3`), live rewind (`F4`),
  auto-save on area change, and suspend/resume on quit.

## Scaling and difficulty

- **Dragon Trial (`--dragon-tier 0..20`):** The primary difficulty and reward dial (`0` = Off,
  `1`-`20` = Dragon Tier I through XX). Pair with the **AI Director** (`off`, `gentle`, `standard`,
  `aggressive`) to adjust pressure dynamically around your chosen tier.
- **Area Monster Level Scaling:** Off by default. Scales regular area enemies up or down relative to
  party level (`under` `P-2`, `close` `P-1`, `equal` `P`, `over` `P+2`, `hard` `P+4`, or a custom
  offset/target).
- **Pack and Boss Scaling:** Independently control enemy pack sizes (`off` through `adaptive`) and
  boss scaling (`native`, `level_matched`, `tiered`).
- **Random Rolls:** Choose between `original` (retail PS1 LCG), `raw_modern` (unbiased
  xoshiro256++), `modern` (xoshiro256++ with bad-luck smoothing), and `lucky` (player-favored).
- **Combat tuning:** Optional sliders for AP cost, Dragon AP cost, end-of-round battle regen,
  uncapped damage/stats (up to `32767`), max party level (up to `255`), and INT/PWR/AGI stat
  scaling.

## Enemy action tickets

When enemy pack scaling spawns more than three enemies in a random encounter, retail AI can dogpile
a single party member or spam AoE spells in the same round. **Enemy Action Tickets**
(`gameplay.enemy_action_tickets`, default `auto`) coordinates oversized random packs (`> 3` living
enemies) using per-round action budgets:

- **Modes:** `off` (retail AI), `auto` (scales budgets smoothly with pack size), `tactical` (tighter
  AoE and attacker caps), `aggressive` (higher offensive pressure), and `custom` (uses your exact
  limits).
- **Custom budgets:** Set maximum **Attackers** (`1`-`8`, default `3`), **AoE** skills (`0`-`3`,
  default `1`), **Support** actions (`0`-`4`, default `2`), and **Defenders** (`0`-`4`, default `2`)
  per round.
- **Anti-Dogpile Targeting (`true` by default):** Spreads single-target offensive hits across living
  party members instead of stacking random focus-fire on one character.
- **Reserve Enemies Observe (`true` by default):** Lets extra enemies without an action ticket
  observe/examine instead of defending.
- **Scope:** Never alters bosses, scripted fights, confused or charging enemies, or normal packs of
  3 or fewer enemies. Disabled under `--vanilla`.

## Party, field, and world

- **Party and skills:** **Party Change Anywhere** (`off`, `joined`, or `all`), **Bench EXP** share,
  **Per-character Level Lock**, **Always Sort** for inventory/abilities, **Master Alert** when a
  master has a skill ready, **Master Learn All** in one conversation, **Free Skill Notes**,
  configurable **Examine/Steal/Escape** odds, and **Master Penalty/Level** adjustments.
- **Exploration and encounters:** **Encounter Rate** slider (`0%` to `10000%`), **No Random
  Encounters** toggle, **Field Step Regen** (default `light` 50%), **Post-Battle Recovery**
  (`cleanse`, `revive`, `revive + cleanse`, or `full`), **Shop Buy/Sell** price multipliers,
  **Desert Compass** HUD, and **Desert Water** drain (`retail`, `half`, `none`).
- **Minigames and Fairy Village:** **Fairy Village Speed** (`0`-`1000x` ticks per battle), **Fish
  Multiplier**, **Keep Fishing Lure** on line snap, and **Fishing Tension** presets.
- **Optional game fixes (`[gameplay.fixes]`):** Both default to `false`:
  - `fix_desert_notes`: fixes two incorrect turns in the USA script's written desert directions.
  - `fix_item_rollback`: preserves swapped equipment when cancelling a queued battle item.
