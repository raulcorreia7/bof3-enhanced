# Scaling and Balance Reference

The standalone `src/scaling/` package (`namespace scaling`) centralizes all Enhanced difficulty,
Dragon Tier (`I..XX`), Enemy Level, turn-regeneration, and crit formulas behind one pure C++23
configuration model (`ScalingConfig`). Every tuning parameter is validated offline by
`tools/balance_sim/` (`make balance-sim`) and can be customized via `data/data_scaling.toml` or a
mod's `scaling_rules` file (see [Mod API](mod-api.md#declarative-scaling-overrides-scaling_rules)).

## Simulation Summary

Latest full sweep (`balance-sim --suite all`):

- **Permutations:** 392,810 across 32 threads in **58.26 ms** (6.74M perms/sec)
- **Catalog:** 5 presets/curves, Dragon Tiers `0..20`, 7 party members (`Ryu`, `Nina`, `Garr`,
  `Teepo`, `Rei`, `Momo`, `Peco`), 7 masters, 6 formations, 14 forms (including `Weretiger`,
  `Force`, `Shadow`, `Eldritch`, `Mammoth`), 89 spells/skills, and 73 enemies
- **Guardrails:** `PASS` (`0` regen stalls, `0` setting violations, `0` overflows, `0` walls)

## Presets and Sweet Spots

Each preset maps directly to live `CheatSettings` defaults (`battle_regen_percent`,
`field_step_regen_percent`, `ap_cost_percent`, `dragon_ap_percent`, `master_penalty_mode`, and curve
profile). Physical skills and basic attacks carry a clear single-target scaling lead
(`kSkillPwrHalfK = 190` vs `kMagicIntHalfK = 250`, widened `skill_cap_pct` vs `magic_cap_pct`, and
`200%` physical crits vs `145%..165%` spell crits) so physical fighters are incentivized to swing
and use physical skills rather than cast AoE magic, while dedicated casters excel on multi-enemy
packs, weaknesses, buffs, and heals:

| Preset    | Curve     |  DT | Mean HTK | Squishy TTD |  Heal% |  Edge% | Score | Dragon Uptime | Status |
| --------- | --------- | --: | -------: | ----------: | -----: | -----: | ----: | ------------: | ------ |
| Off       | Off       |   0 |     7.41 |        4.00 | 105.04 |   0.00 | 78.78 |            17 | PASS   |
| Balanced  | Balanced  |   0 |     6.26 |        3.77 | 118.38 |  18.27 | 88.64 |            18 | PASS   |
| Dynamic   | Dynamic   |   2 |     6.64 |        3.25 | 125.12 |  11.53 | 91.27 |            21 | PASS   |
| Challenge | Challenge |   5 |     9.21 |        2.26 | 130.63 | -19.59 | 72.55 |            20 | PASS   |
| Overdrive | Overdrive |   4 |     6.65 |        2.57 | 138.90 |  11.37 | 90.68 |            25 | PASS   |

![Preset sweet-spot scores, TTD, and dragon uptime](assets/scaling/preset_curves_and_scores.svg)

## Mob-Tier Pacing (Normal, Mini-Boss, and Boss HTK)

| Preset    | Normal Off | Normal On | Mini-Boss Off | Mini-Boss On | Boss Off | Boss On |
| --------- | ---------: | --------: | ------------: | -----------: | -------: | ------: |
| Off       |       2.27 |      2.27 |          8.07 |         8.07 |    16.98 |   16.98 |
| Balanced  |       1.94 |      2.01 |          7.27 |         7.56 |    15.89 |   18.40 |
| Dynamic   |       1.99 |      2.07 |          7.12 |         7.45 |    14.60 |   17.12 |
| Challenge |       2.85 |      2.92 |         10.12 |        10.38 |    19.83 |   21.40 |
| Overdrive |       2.07 |      2.17 |          7.38 |         7.80 |    14.32 |   17.47 |

![Mob-tier pacing and boss anti-sponge regen guardrail](assets/scaling/regen_and_pacing.svg)

## Regen-Off vs Regen-On Pacing and Boss Anti-Sponge

`scaling::EvalTurnRegenRateBp` and `scaling::EvalTurnRegenPerRound` drive both live combat
(`ComputeCombatRegenRateBp`) and `balance-sim`. Normal enemies scale healing regen by
`enemy_turn_regen_normal_factor = 0.65` and bosses by `enemy_turn_regen_boss_factor = 0.20`, keeping
every preset strictly below the `0.35` boss regen-to-DPR stall threshold:

| Preset    |  DT | Regen% | TTD Off | TTD On | Dragon Uptime Off | Dragon Uptime On | Max Boss Regen/DPR | Stalls | Status |
| --------- | --: | -----: | ------: | -----: | ----------------: | ---------------: | -----------------: | -----: | ------ |
| Off       |   0 |      0 |    2.67 |   2.67 |                 3 |                3 |               0.00 |      0 | PASS   |
| Balanced  |   0 |    100 |    2.72 |   2.88 |                 3 |                3 |               0.26 |      0 | PASS   |
| Dynamic   |   2 |    125 |    2.48 |   2.74 |                 5 |                7 |               0.27 |      0 | PASS   |
| Challenge |   5 |     50 |    2.26 |   2.36 |                 4 |                4 |               0.14 |      0 | PASS   |
| Overdrive |   4 |    150 |    2.35 |   2.70 |                10 |               28 |               0.31 |      0 | PASS   |

## Dynamic Enemy Pack Scaling per Dragon Tier

In `Adaptive` pack mode (`kEnemyPackAdaptive`), encounter slot spawn weights taper smoothly from
retail `{16, 16, 16, 10, 8, 6, 4, 2}/16` toward non-saturated ceilings
`{16, 16, 16, 14, 13, 11, 9, 7}/16` at DT 20 so high-tier random encounters never lock all 8 slots
to 100%. Reinforcements roll deterministically per battle via
`scaling::RollDynamicReinforcementCount` across Dragon Tier bands:

| Dragon Tier Band | +0 Reinforcements | +1 Reinforcement | +2 Reinforcements | +3 Reinforcements |
| ---------------- | ----------------: | ---------------: | ----------------: | ----------------: |
| DT 1..4          |               55% |              35% |               10% |                0% |
| DT 5..9          |               30% |              45% |               20% |                5% |
| DT 10..14        |               20% |              35% |               30% |               15% |
| DT 15..20        |               15% |              25% |               35% |               25% |

## Physical vs INT/Spell Crit Scaling and Catch-Up

Both `scaling::EvalPhysicalCritChancePct` and `scaling::EvalSpellCritChancePct` pass non-guaranteed
crit rates through a shared hyperbolic soft knee (`crit_soft_knee_pct = 22`) and ceiling
(`max_non_guaranteed_crit_pct = 40`). Guaranteed `100%` skills remain `100%`, while regular AGI and
INT crits scale smoothly without turning into 100% spam and converge within `<= 5%` across mid-game
through Lv 255:

| Level |  DT | Phys Crit% | INT/Spell Crit% | Gap% | Phys Exp DPR | Spell Exp DPR | Capped \<=40% | Catch-Up |
| ----: | --: | ---------: | --------------: | ---: | -----------: | ------------: | ------------- | -------- |
|    15 |   0 |         12 |              10 |    2 |       168.00 |        115.50 | PASS          | PASS     |
|    30 |   2 |         15 |              14 |    1 |       397.90 |        267.50 | PASS          | PASS     |
|    50 |   4 |         14 |              16 |    2 |       565.40 |        451.40 | PASS          | PASS     |
|    70 |   6 |         16 |              19 |    3 |       693.70 |        545.30 | PASS          | PASS     |
|    99 |  10 |         20 |              22 |    2 |       890.40 |        659.30 | PASS          | PASS     |
|   150 |  14 |         23 |              24 |    1 |      1237.40 |        884.80 | PASS          | PASS     |
|   200 |  18 |         25 |              25 |    0 |      1605.00 |       1134.00 | PASS          | PASS     |
|   255 |  20 |         27 |              26 |    1 |      1996.40 |       1387.60 | PASS          | PASS     |

![Physical vs INT/Spell crit scaling and catch-up](assets/scaling/crit_catchup.svg)

## Dragon Tier Threat Monotonicity (DT 0..20)

Sampled on Lv 50 Dragonfly vs Nina; every attack channel grows monotonically from DT 0 (`I`) to DT
20 (`XX`):

![Dragon Tier 0..20 escalation and threat monotonicity](assets/scaling/dragon_tier_0_20.svg)

## Low-Level Enemy Upscaling (Archetype Preservation)

Under `Dynamic` DT 2, early-game enemies scale up cleanly through post-game Lv 255 while preserving
their original stat archetypes (physical Goblin vs caster Mage Goo):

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

All 7 playable characters, 7 masters, 6 formations, and 6 representative party trios are swept
across every preset and phase (`180` party/formation combinations in `party.csv`):

| Character | Base HP | Base AP | Base PWR | Base DEF | Base AGI | Base INT | Base Crit% | Archetype                                  |
| --------- | ------: | ------: | -------: | -------: | -------: | -------: | ---------: | ------------------------------------------ |
| Ryu       |      25 |      10 |       14 |       10 |        9 |        8 |          8 | All-rounder / Dragon Forms                 |
| Nina      |      20 |      18 |        8 |        7 |       10 |       14 |          5 | Primary Caster / Healer                    |
| Garr      |      32 |       8 |       18 |       14 |        6 |        6 |          7 | Heavy Physical Bruiser                     |
| Teepo     |      26 |      12 |       14 |       10 |       10 |        9 |          8 | Balanced Hybrid                            |
| Rei       |      24 |      10 |       12 |        9 |       14 |        9 |         12 | Speed / Crit / Weretiger                   |
| Momo      |      24 |      15 |       11 |        9 |        7 |       13 |          6 | Support / Heavy Magic                      |
| Peco      |      34 |      10 |       15 |       13 |        5 |        5 |         10 | Tank / Innate Regen (110% heal, 90% drain) |

- **Masters (`None`, `Bunyan`, `Mygas`, `Fahl`, `Meryleep`, `Deis`, `Ladon`):** Verified under
  `master_penalty_mode` `0..2` (`Off`, `Halved`, `No Penalties`) with monotonic stat growth and zero
  negative-stat collapse.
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

## Ability Sweet-Spot Reference (89 Abilities Across 25 Categories)

| Category                                     | Count | Abilities Covered                                                                                                                                                          |
| -------------------------------------------- | ----: | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `magic`                                      |    18 | Burn, Simoon, Sirocco, Inferno, Frost, Iceblast, Blizzard, Thunder, Electrical, Myollnir, Jolt, Sever, Cyclone, Typhoon, Quake, Flare, Ragnarok, Kyrie                     |
| `phys`                                       |    11 | BasicAttack, DoubleBlow, Aura, SuperCombo, MindSword, Shadowwalk, Blitz, Jump, Bonebreak, Cleave, TripleBlow                                                               |
| `buff`                                       |    11 | Protect, Shield, Might, Speed, Enlighten, Focus, LastResort, Barrier, WarShout, Inspire, Resist                                                                            |
| `breath`                                     |     7 | FlameBreath, FrostBreath, ThunderBreath, KaiserBreath, MiracleBreath, DragonBreath, ShadowBreath                                                                           |
| `debuff`                                     |     6 | Weaken, Blunt, Slow, Feeble, MindFlay, Curse                                                                                                                               |
| `status`                                     |     6 | Sleep, Silence, Confuse, Blind, Poison, Hypnosis                                                                                                                           |
| `heal`                                       |     4 | Heal, Rejuvenate, Restore, Vitalize                                                                                                                                        |
| `revive`                                     |     3 | RaiseDead, Resurrect, Ammonia                                                                                                                                              |
| `dragon`                                     |     2 | AuraSmash, MeteorStrike                                                                                                                                                    |
| `item_dmg` / `item_heal` / `item_ap`         |     5 | Molotov, Napalm, HealingHerb, MoonDrop, WisdomFruit                                                                                                                        |
| `drain_hp` / `drain_ap` / `pct_hp` / `death` |     4 | LeechPower, MagicBall, Disembowel, Death                                                                                                                                   |
| `utility` / `weapon_proc`                    |     2 | Sanctuary, ElementalWeaponProc                                                                                                                                             |
| `e_*` (Enemy Attacks, 8 categories)          |    10 | EnemyPhysAttack, EnemyHeavyStrike, EnemyElemSpellSingle, EnemyElemSpellAoE, EnemyBreathAoE, EnemyDragonBreath, EnemyBossSpecial, EnemyDrain, EnemyDebuff, EnemyVenomStatus |

![All 14 forms and 89-ability catalog sweet-spot coverage](assets/scaling/abilities_and_dragons.svg)

## All-Settings Stress Matrix

| Category          | Setting                                     | Samples | Violations | Overflows |    Min |     Max | Monotonic | Bounds | Status |
| ----------------- | ------------------------------------------- | ------: | ---------: | --------: | -----: | ------: | --------- | ------ | ------ |
| sliders           | magic_int_scaling                           |       9 |          0 |         0 | 138.00 |  278.00 | PASS      | PASS   | PASS   |
| sliders           | skill_pwr_scaling                           |       9 |          0 |         0 | 108.00 |  308.00 | PASS      | PASS   | PASS   |
| sliders           | healing_int_scaling                         |       9 |          0 |         0 | 146.00 |  274.00 | PASS      | PASS   | PASS   |
| sliders           | crit_agi_scaling                            |       9 |          0 |         0 |  96.00 |  110.00 | PASS      | PASS   | PASS   |
| sliders           | turn_speed_scaling                          |       9 |          0 |         0 |  91.00 |  115.00 | PASS      | PASS   | PASS   |
| sliders           | battle_regen_percent                        |       9 |          0 |         0 | -78.00 |  136.00 | PASS      | PASS   | PASS   |
| sliders           | field_step_regen_percent                    |       9 |          0 |         0 |  16.00 |   66.00 | PASS      | PASS   | PASS   |
| enemy_level       | presets_offset_target                       |      21 |          0 |         0 | -29.00 |   50.00 | PASS      | PASS   | PASS   |
| director          | modes_0_to_3                                |       4 |          0 |         0 |   0.00 |    7.00 | PASS      | PASS   | PASS   |
| encounters        | pack_0_4_and_boss_0_2                       |     614 |          0 |         0 |   0.00 |    3.00 | PASS      | PASS   | PASS   |
| combat_rules      | spell_crit_caps_rng_masters                 |      30 |          0 |         0 |   0.00 |  100.00 | PASS      | PASS   | PASS   |
| economy_adventure | prices_ap_drops_steal_learn_escape          |      17 |          0 |         0 |   0.00 | 1500.00 | PASS      | PASS   | PASS   |
| cartesian_100k    | curves_dt_lv_tiers_boss_regen_sliders_forms |  352800 |          0 |         0 |   0.34 |  327.67 | PASS      | PASS   | PASS   |

## Running the Simulator

```sh
# Build and run the full 392k-permutation sweep
make balance-sim

# Regenerate the 6 vector SVG charts in docs/assets/scaling/ (stdlib only)
python3 tools/balance_sim/analyze.py --in build/balance-sim --charts-only --docs-charts docs/assets/scaling

# Fast smoke test (~4 ms)
./build/balance-sim/balance_sim --self-test

# Dump canonical schema and validate a custom scaling.toml override
./build/balance-sim/balance_sim --dump-scaling > scaling.toml
./build/balance-sim/balance_sim --scaling scaling.toml --suite all
```
