# Scaling and Balance Guide

Enhanced Edition brings all difficulty, Dragon Tier (`I..XX`), enemy level scaling, turn
regeneration, and critical-hit tuning into one shared configuration. Every setting is checked
offline by the balance simulator (`make balance-sim`) and can be customized via
`data/data_scaling.toml` or a mod's `scaling_rules` file (see
[Mod API](mod-api.md#declarative-scaling-overrides-scaling_rules) for modder keys).

## Simulation Summary

Latest full sweep (`balance-sim --suite all`):

- **Combinations tested:** 392,810 across 32 threads in **58.26 ms** (6.74M/sec)
- **Coverage:** 5 presets/curves, Dragon Tiers `0..20`, 7 party members (`Ryu`, `Nina`, `Garr`,
  `Teepo`, `Rei`, `Momo`, `Peco`), 7 masters, 6 formations, 14 forms (including `Weretiger`,
  `Force`, `Shadow`, `Eldritch`, `Mammoth`), 89 spells/skills, and 73 enemies
- **Balance checks:** `PASS` (`0` regen stalls, `0` setting violations, `0` overflows, `0` walls)

## Presets and Sweet Spots

Each preset sets matching defaults for battle and field regeneration, AP and Dragon AP costs, master
penalties, and the combat curve. Physical fighters keep a clear single-target lead (`200%` physical
crits vs `145%..165%` spell crits and stronger physical skill scaling) so swinging and using
physical skills stays rewarding, while casters shine against multi-enemy packs, elemental
weaknesses, buffs, and healing:

| Preset    | Curve     |  DT | Mean HTK | Squishy TTD |  Heal% |  Edge% | Score | Dragon Uptime | Status |
| --------- | --------- | --: | -------: | ----------: | -----: | -----: | ----: | ------------: | ------ |
| Off       | Off       |   0 |     7.41 |        4.00 | 105.04 |   0.00 | 78.78 |            17 | PASS   |
| Balanced  | Balanced  |   0 |     6.26 |        3.77 | 118.38 |  18.27 | 88.64 |            18 | PASS   |
| Dynamic   | Dynamic   |   2 |     6.64 |        3.25 | 125.12 |  11.53 | 91.27 |            21 | PASS   |
| Challenge | Challenge |   5 |     9.21 |        2.26 | 130.63 | -19.59 | 72.55 |            20 | PASS   |
| Overdrive | Overdrive |   4 |     6.65 |        2.57 | 138.90 |  11.37 | 90.68 |            25 | PASS   |

![Preset sweet-spot scores, TTD, and dragon uptime](assets/scaling/preset_curves_and_scores.svg)

## Battle Pacing by Enemy Class (Normal, Mini-Boss, and Boss HTK)

| Preset    | Normal Off | Normal On | Mini-Boss Off | Mini-Boss On | Boss Off | Boss On |
| --------- | ---------: | --------: | ------------: | -----------: | -------: | ------: |
| Off       |       2.27 |      2.27 |          8.07 |         8.07 |    16.98 |   16.98 |
| Balanced  |       1.94 |      2.01 |          7.27 |         7.56 |    15.89 |   18.40 |
| Dynamic   |       1.99 |      2.07 |          7.12 |         7.45 |    14.60 |   17.12 |
| Challenge |       2.85 |      2.92 |         10.12 |        10.38 |    19.83 |   21.40 |
| Overdrive |       2.07 |      2.17 |          7.38 |         7.80 |    14.32 |   17.47 |

![Battle pacing and boss regeneration cap](assets/scaling/regen_and_pacing.svg)

## Battle Regen Off vs On and Boss Regen Cap

End-of-round regeneration uses the same rules in live combat and in the simulator. Normal enemies
recover at `65%` of the standard rate and bosses recover at `20%`, keeping every preset safely below
the `0.35` boss regen-to-damage stall limit:

| Preset    |  DT | Regen% | TTD Off | TTD On | Dragon Uptime Off | Dragon Uptime On | Max Boss Regen/DPR | Stalls | Status |
| --------- | --: | -----: | ------: | -----: | ----------------: | ---------------: | -----------------: | -----: | ------ |
| Off       |   0 |      0 |    2.67 |   2.67 |                 3 |                3 |               0.00 |      0 | PASS   |
| Balanced  |   0 |    100 |    2.72 |   2.88 |                 3 |                3 |               0.26 |      0 | PASS   |
| Dynamic   |   2 |    125 |    2.48 |   2.74 |                 5 |                7 |               0.27 |      0 | PASS   |
| Challenge |   5 |     50 |    2.26 |   2.36 |                 4 |                4 |               0.14 |      0 | PASS   |
| Overdrive |   4 |    150 |    2.35 |   2.70 |                10 |               28 |               0.31 |      0 | PASS   |

## Dynamic Enemy Packs per Dragon Tier

In `Adaptive` pack mode, extra enemy slots scale up gradually toward Dragon Tier 20 without ever
locking all 8 slots to 100%. Reinforcements vary from battle to battle across Dragon Tier bands:

| Dragon Tier Band | +0 Reinforcements | +1 Reinforcement | +2 Reinforcements | +3 Reinforcements |
| ---------------- | ----------------: | ---------------: | ----------------: | ----------------: |
| DT 1..4          |               55% |              35% |               10% |                0% |
| DT 5..9          |               30% |              45% |               20% |                5% |
| DT 10..14        |               20% |              35% |               30% |               15% |
| DT 15..20        |               15% |              25% |               35% |               25% |

## Physical vs Spell Crit Scaling

Regular physical and spell critical rates taper gently above `22%` and top out at `40%`.
Guaranteed-crit skills always stay at `100%`, while regular AGI and INT crits grow steadily without
turning every attack into a crit and stay within `5%` of each other from mid-game through Lv 255:

| Level |  DT | Phys Crit% | Spell Crit% | Gap% | Phys Exp DPR | Spell Exp DPR | Capped \<=40% | Catch-Up |
| ----: | --: | ---------: | ----------: | ---: | -----------: | ------------: | ------------- | -------- |
|    15 |   0 |         12 |          10 |    2 |       168.00 |        115.50 | PASS          | PASS     |
|    30 |   2 |         15 |          14 |    1 |       397.90 |        267.50 | PASS          | PASS     |
|    50 |   4 |         14 |          16 |    2 |       565.40 |        451.40 | PASS          | PASS     |
|    70 |   6 |         16 |          19 |    3 |       693.70 |        545.30 | PASS          | PASS     |
|    99 |  10 |         20 |          22 |    2 |       890.40 |        659.30 | PASS          | PASS     |
|   150 |  14 |         23 |          24 |    1 |      1237.40 |        884.80 | PASS          | PASS     |
|   200 |  18 |         25 |          25 |    0 |      1605.00 |       1134.00 | PASS          | PASS     |
|   255 |  20 |         27 |          26 |    1 |      1996.40 |       1387.60 | PASS          | PASS     |

![Physical vs spell crit scaling and catch-up](assets/scaling/crit_catchup.svg)

## Dragon Tier Threat Progression (DT 0..20)

Sampled on Lv 50 Dragonfly vs Nina; every enemy attack type climbs steadily from DT 0 (`Off`) to DT
20 (`XX`):

![Dragon Tier 0..20 threat progression](assets/scaling/dragon_tier_0_20.svg)

## Early-Game Enemies Scaled to High Levels

Under `Dynamic` DT 2, early enemies scale smoothly up through Lv 255 while keeping their original
fighter or caster identity (physical Goblin vs spellcasting Mage Goo):

| Enemy    | Base Lv | Party Lv |   HP | PWR | DEF | INT |  HTK |   TTD | Status |
| -------- | ------: | -------: | ---: | --: | --: | --: | ---: | ----: | ------ |
| Goblin   |       2 |       15 |  359 |  63 |  30 |  24 | 2.15 |  6.55 | PASS   |
| Goblin   |       2 |       50 | 1511 | 162 |  72 |  61 | 0.84 | 12.44 | PASS   |
| Goblin   |       2 |       99 | 2329 | 258 |  93 |  80 | 1.14 |  9.58 | PASS   |
| Goblin   |       2 |      255 | 3926 | 412 | 127 | 113 | 1.37 |  6.85 | PASS   |
| Mage Goo |       6 |       15 |  310 |  42 |  25 |  50 | 2.12 |  3.79 | PASS   |
| Mage Goo |       6 |       50 | 1304 | 108 |  60 | 129 | 0.90 |  8.29 | PASS   |
| Mage Goo |       6 |       99 | 2010 | 172 |  78 | 171 | 1.34 |  8.89 | PASS   |
| Mage Goo |       6 |      255 | 3388 | 275 | 106 | 240 | 1.89 | 10.02 | PASS   |

## Party Members, Masters, and Formations

All 7 playable characters, 7 masters, 6 formations, and 6 representative party trios are tested
across every preset and story phase (`180` party and formation combinations):

| Character | Base HP | Base AP | Base PWR | Base DEF | Base AGI | Base INT | Base Crit% | Role                                       |
| --------- | ------: | ------: | -------: | -------: | -------: | -------: | ---------: | ------------------------------------------ |
| Ryu       |      25 |      10 |       14 |       10 |        9 |        8 |          8 | All-rounder / Dragon Forms                 |
| Nina      |      20 |      18 |        8 |        7 |       10 |       14 |          5 | Primary Caster / Healer                    |
| Garr      |      32 |       8 |       18 |       14 |        6 |        6 |          7 | Heavy Physical Bruiser                     |
| Teepo     |      26 |      12 |       14 |       10 |       10 |        9 |          8 | Balanced Hybrid                            |
| Rei       |      24 |      10 |       12 |        9 |       14 |        9 |         12 | Speed / Crit / Weretiger                   |
| Momo      |      24 |      15 |       11 |        9 |        7 |       13 |          6 | Support / Heavy Magic                      |
| Peco      |      34 |      10 |       15 |       13 |        5 |        5 |         10 | Tank / Innate Regen (110% heal, 90% drain) |

- **Masters (`None`, `Bunyan`, `Mygas`, `Fahl`, `Meryleep`, `Deis`, `Ladon`):** Verified under
  Retail, Half, and None penalty modes with steady stat growth and zero negative-stat collapse.
- **Formations (`Normal`, `Attack`, `Defense`, `Chain`, `Magic`, `Refuge`):** `Attack` (+20% PWR,
  -15% DEF), `Defense` (+25% DEF, 0.75x damage taken), `Chain` (+12% AGI), `Magic` (caster synergy),
  and `Refuge` (+8% DEF, +10% INT, 0.92x damage taken, bonus heal regen).

![Party members, masters DPR, and formation synergy](assets/scaling/party_and_masters.svg)

## Forms Catalog (14 Forms: Dragons and Weretiger)

| Form      | HP Mult | PWR Mult | DEF Mult | AGI Mult | INT Mult | Init AP | Upkeep AP |
| --------- | ------: | -------: | -------: | -------: | -------: | ------: | --------: |
| Human     |    1.00 |     1.00 |     1.00 |     1.00 |     1.00 |       0 |         0 |
| Whelp     |    1.15 |     1.25 |     1.15 |     1.00 |     1.15 |       4 |         2 |
| Warrior   |    1.25 |     1.40 |     1.30 |     1.05 |     1.20 |       8 |         5 |
| Myrmidon  |    1.20 |     1.45 |     1.20 |     1.25 |     1.25 |      10 |         6 |
| Behemoth  |    1.45 |     1.50 |     1.40 |     0.85 |     1.10 |      10 |         7 |
| Trygon    |    1.30 |     1.35 |     1.25 |     1.15 |     1.35 |      12 |         8 |
| Tiamat    |    1.35 |     1.40 |     1.35 |     1.10 |     1.45 |      14 |         9 |
| Pygmy     |    1.10 |     1.20 |     1.10 |     1.30 |     1.20 |       6 |         3 |
| Kaiser    |    1.40 |     1.55 |     1.45 |     1.30 |     1.45 |      16 |        10 |
| Weretiger |    1.25 |     1.65 |     1.15 |     1.45 |     0.85 |      10 |         5 |
| Force     |    1.28 |     1.45 |     1.30 |     1.10 |     1.25 |      10 |         5 |
| Shadow    |    1.18 |     1.38 |     1.12 |     1.42 |     1.32 |      10 |         5 |
| Eldritch  |    1.20 |     1.18 |     1.22 |     1.18 |     1.60 |      12 |         6 |
| Mammoth   |    1.60 |     1.42 |     1.55 |     0.80 |     1.05 |      12 |         6 |

## Ability Coverage (89 Abilities Across 25 Categories)

| Category                          | Count | Abilities Covered                                                                                                                                                          |
| --------------------------------- | ----: | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Offensive Magic                   |    18 | Burn, Simoon, Sirocco, Inferno, Frost, Iceblast, Blizzard, Thunder, Electrical, Myollnir, Jolt, Sever, Cyclone, Typhoon, Quake, Flare, Ragnarok, Kyrie                     |
| Physical Skills                   |    11 | BasicAttack, DoubleBlow, Aura, SuperCombo, MindSword, Shadowwalk, Blitz, Jump, Bonebreak, Cleave, TripleBlow                                                               |
| Buffs                             |    11 | Protect, Shield, Might, Speed, Enlighten, Focus, LastResort, Barrier, WarShout, Inspire, Resist                                                                            |
| Breath Skills                     |     7 | FlameBreath, FrostBreath, ThunderBreath, KaiserBreath, MiracleBreath, DragonBreath, ShadowBreath                                                                           |
| Debuffs                           |     6 | Weaken, Blunt, Slow, Feeble, MindFlay, Curse                                                                                                                               |
| Status Spells                     |     6 | Sleep, Silence, Confuse, Blind, Poison, Hypnosis                                                                                                                           |
| Healing                           |     4 | Heal, Rejuvenate, Restore, Vitalize                                                                                                                                        |
| Revive                            |     3 | RaiseDead, Resurrect, Ammonia                                                                                                                                              |
| Dragon Specials                   |     2 | AuraSmash, MeteorStrike                                                                                                                                                    |
| Combat Items (Damage, Heal, AP)   |     5 | Molotov, Napalm, HealingHerb, MoonDrop, WisdomFruit                                                                                                                        |
| Drain, Percent HP, and Instant KO |     4 | LeechPower, MagicBall, Disembowel, Death                                                                                                                                   |
| Utility and Weapon Procs          |     2 | Sanctuary, ElementalWeaponProc                                                                                                                                             |
| Enemy Attacks (8 categories)      |    10 | EnemyPhysAttack, EnemyHeavyStrike, EnemyElemSpellSingle, EnemyElemSpellAoE, EnemyBreathAoE, EnemyDragonBreath, EnemyBossSpecial, EnemyDrain, EnemyDebuff, EnemyVenomStatus |

![All 14 forms and 89-ability catalog coverage](assets/scaling/abilities_and_dragons.svg)

## All-Settings Stress Matrix

| Area            | Coverage                                 | Samples | Violations | Overflows |    Min |     Max | Smooth | Bounds | Status |
| --------------- | ---------------------------------------- | ------: | ---------: | --------: | -----: | ------: | ------ | ------ | ------ |
| Combat Sliders  | Magic INT Scaling                        |       9 |          0 |         0 | 138.00 |  278.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Physical Skill PWR Scaling               |       9 |          0 |         0 | 108.00 |  308.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Healing INT Scaling                      |       9 |          0 |         0 | 146.00 |  274.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Crit AGI Scaling                         |       9 |          0 |         0 |  96.00 |  110.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Turn Speed Scaling                       |       9 |          0 |         0 |  91.00 |  115.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Battle Turn Regen                        |       9 |          0 |         0 | -78.00 |  136.00 | PASS   | PASS   | PASS   |
| Combat Sliders  | Field Step Regen                         |       9 |          0 |         0 |  16.00 |   66.00 | PASS   | PASS   | PASS   |
| Enemy Level     | Presets, Offset, and Fixed Target        |      21 |          0 |         0 | -29.00 |   50.00 | PASS   | PASS   | PASS   |
| Director        | Off, Gentle, Standard, Aggressive        |       4 |          0 |         0 |   0.00 |    7.00 | PASS   | PASS   | PASS   |
| Encounters      | Pack Scaling and Boss Scaling Modes      |     614 |          0 |         0 |   0.00 |    3.00 | PASS   | PASS   | PASS   |
| Combat Rules    | Spell Crits, Caps, RNG, and Masters      |      30 |          0 |         0 |   0.00 |  100.00 | PASS   | PASS   | PASS   |
| Economy & World | Prices, AP, Drops, Steal, Learn, Escape  |      17 |          0 |         0 |   0.00 | 1500.00 | PASS   | PASS   | PASS   |
| Full Sweep      | Curves, DT, Levels, Bosses, Regen, Forms |  352800 |          0 |         0 |   0.34 |  327.67 | PASS   | PASS   | PASS   |

## Adaptive Pacing for a Story JRPG (Dragon Trial Director)

Breath of Fire III is a linear story JRPG with finite bosses, dungeon stretches, and Camp or Inn
rest stops. The Dragon Trial Director adapts your active Dragon Tier around your chosen baseline
using signals tailored to a single playthrough:

### How Challenge and Rewards Rise

- **Clean Winning Streaks:** Winning regular battles briskly with no KOs and high HP (`75%` or
  higher for a decisive win, `80%` or higher for a clean win) builds Tension and Momentum bonus
  rewards.
- **Story Boss Victories:** Defeating a Mini-Boss, Major Boss, or Superboss cleanly (no KOs and at
  least `65%` average HP) gives a dedicated tension boost so mastering a story milestone raises the
  stakes for the next stretch.
- **Dungeon Chains:** Fighting consecutive battles without resting at Camp or an Inn builds a
  Dungeon Chain. Every few victories adds extra tension, rewarding deep dungeon pushes with higher
  Dragon Tier multipliers.
- **Anytime Manual Control:** You can always raise or lower Dragon Tier (`0..20`) directly in
  settings between battles.

### How Pressure Eases

- **Camp and Inn Rest:** Pitching camp or staying at an inn resets your Dungeon Chain, clears active
  streaks and excess tension, and gently relaxes an elevated tier back toward your baseline (never
  dropping below your chosen baseline).
- **HP and AP Attrition:** Finishing fights with KOs, low HP (below `45%`), or low AP (`20%` or less
  AP with under `60%` HP) lowers tension so long dungeon corridors stay fair.
- **Immediate Relief After a Wipe:** A party wipe always drops the active tier by `-1` right away,
  without waiting out a cooldown, so consecutive losses on a story boss never stall you. Escaping in
  rough shape also eases the tier by `-1`.
- **Chapter Transitions:** Moving into a new story chapter clears old streaks and nudges any tier
  drift 1 step back toward your baseline.

## Scaling Glossary

| Term                       | Values                                                     | Meaning                                                                                                                                                     |
| :------------------------- | :--------------------------------------------------------- | :---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Dragon Tier (`DT`)**     | `0..20` (`Off`, `I..XX`)                                   | Unified difficulty and reward tier scaling enemy stats, level, pack size, EXP, Zenny, drop/steal odds, and party headroom together.                         |
| **Dragon Trial Director**  | `Off`, `Gentle`, `Standard`, `Aggressive`                  | Adaptive difficulty tracker that raises or lowers your active Dragon Tier around your chosen baseline as you play.                                          |
| **Max Drift**              | `0`, `4`, `8`, `20`                                        | How far above or below your baseline tier the Director is allowed to move for each mode.                                                                    |
| **Tension**                | Signed score                                               | Running combat-pressure meter; filling it raises Dragon Tier by `+1`, while dropping into negative relief lowers it by `-1`.                                |
| **Momentum**               | `0%..24%` (`+8%` per streak)                               | Bonus reward multiplier earned from consecutive decisive wins before the next tier shift.                                                                   |
| **Dungeon Chain**          | `0+` battles                                               | Consecutive victories since your last Camp or Inn rest; raises tension over time and resets on rest, escape, wipe, or chapter change.                       |
| **Scaling Curve**          | `Off`, `Balanced`, `Dynamic`, `Challenge`, `Overdrive`     | Combat profile setting stat caps, physical vs magic balance, spell crit damage, comeback bonus, weakness bonus, and regen pacing.                           |
| **Enemy Level Scaling**    | `Off`, `Under`, `Close`, `Equal`, `Over`, `Hard`, `Custom` | Optional enemy-level matching relative to your party average level, plus custom offset (`-50..+50`) and fixed level target (`0..255`).                      |
| **Enemy Identity**         | `0.55x..2.25x`                                             | Ratio keeping each monster's original fighter or caster stat profile intact when scaled up from early areas to Lv 255.                                      |
| **Boss Scaling Mode**      | `Native`, `Matched`, `Tiered`                              | Chooses whether bosses keep original levels (`Native`), follow normal scaling (`Matched`), or use dedicated boss tier scaling (`Tiered`).                   |
| **Dynamic Pack Scaling**   | `Off`, `Subtle`, `Balanced`, `Swarm`, `Adaptive`           | Controls extra enemy slots and battle reinforcements (`+0..+3`) without filling all 8 slots every time.                                                     |
| **Crit Cap**               | `22%` taper, `40%` ceiling                                 | Diminishing returns above `22%` and a `40%` cap on regular physical and spell crits so critical hits stay impactful (guaranteed-crit skills remain `100%`). |
| **Opposed Stat Ratio**     | `80%..125%`                                                | Bounded attacker-vs-defender stat comparison (`PWR/DEF`, `INT/INT`, `AGI/AGI`) preventing one-shot snowballs or zero-damage walls.                          |
| **Comeback Bonus**         | `0%..20%` peak                                             | Low-HP resilience and damage boost that kicks in when a party member is critically wounded.                                                                 |
| **HTK (Hits to Kill)**     | Turns / hits                                               | Average player attacks needed to defeat an enemy; targets brisk regular fights (`~2`) and tense bosses (`~14..21`).                                         |
| **TTD (Turns to Die)**     | Turns                                                      | Average enemy turns needed to KO a fragile party member, tuned to avoid unfair 1-turn wipes.                                                                |
| **DPR (Damage per Round)** | Damage / turn                                              | Expected single-turn damage output including critical hits.                                                                                                 |
| **Boss Regen/DPR**         | Ratio (under `0.35`)                                       | Boss per-round HP recovery divided by party damage per round; boss regen is reduced to `20%` so fights never stalemate.                                     |
| **Dragon Uptime**          | Turns                                                      | Sustainable turns in Dragon Form given initial AP, per-turn upkeep, Dragon AP cost, and battle AP regeneration.                                             |

## Running the Balance Simulator

```sh
# Build and run the full 392k-combination sweep
make balance-sim

# Regenerate the 6 vector SVG charts in docs/assets/scaling/
python3 tools/balance_sim/analyze.py --in build/balance-sim --charts-only --docs-charts docs/assets/scaling

# Fast self-test (~4 ms)
./build/balance-sim/balance_sim --self-test

# Export default rules and validate a custom scaling.toml override
./build/balance-sim/balance_sim --dump-scaling > scaling.toml
./build/balance-sim/balance_sim --scaling scaling.toml --suite all
```
