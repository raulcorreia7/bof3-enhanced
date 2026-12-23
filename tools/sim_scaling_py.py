#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = [
#     "numpy>=2.0",
#     "scipy>=1.14",
#     "polars>=1.0",
# ]
# ///
"""Vectorized Breath of Fire III scaling, formation, preset, and director simulator.

Mirrors src/api/runtime/scaling_math.h bit-for-bit across all 7 characters,
35 unordered trios C(7,3), 210 ordered slot permutations P(7,3), 6 retail formations,
9 scaling curves, 6 scaling presets, 25 enemies across 5 tiers, pack modes,
Dragon Trials (-5..+16), elemental/property archetypes, and the DragonTrialDirector
multi-battle convergence state machine.
"""

from __future__ import annotations

import argparse
import csv
import itertools
import sys
import time
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path

import numpy as np
import polars as pl
from scipy import stats

# ---------------------------------------------------------------------------
# Constants mirrored from src/api/runtime/scaling_math.h
# ---------------------------------------------------------------------------

PERCENT = 100
PARTY_EDGE_MAX_PCT = 10
ENEMY_LEVEL_ANCHOR = 2.0
MAX_SETTING_FACTOR_HYP = 1.5

BOSS_SCALING_NATIVE = 0
BOSS_SCALING_MATCHED = 1
BOSS_SCALING_TIERED = 2

ENEMY_PACK_OFF = 0
ENEMY_PACK_SUBTLE = 1
ENEMY_PACK_BALANCED = 2
ENEMY_PACK_SWARM = 3
ENEMY_PACK_ADAPTIVE = 4

BATTLE_STAT_CAP = 32767
DAMAGE_CAP_UNCAPPED = 32767
ENEMY_HP_CAP = 32767
ENEMY_AP_CAP = 32767
ENEMY_EXP_CAP = 65535
ENEMY_ZENNY_CAP = 65535
MAX_LEVEL_RETAIL = 99
MAX_LEVEL_UNLOCKED = 255

WORLD_TIER_MIN = -5
WORLD_TIER_NEUTRAL = 0
WORLD_TIER_MAX = 16
WT_POS_HP_BASE = 1.10
WT_POS_AP_BASE = 1.06
WT_POS_CORE_BASE = 1.032
WT_POS_DEF_BASE = 1.016
WT_POS_AGI_BASE = 1.015
WT_POS_ABILITY_BASE = 1.035
WT_POS_EXP_BASE = 1.14
WT_POS_ZENNY_BASE = 1.12
WT_POS_RATE_PER_TIER = 8
WT_POS_PACK_DIV = 4
WT_NEG_HP_BASE = 0.86
WT_NEG_CORE_BASE = 0.92
WT_NEG_AGI_BASE = 0.95
WT_NEG_REWARD_BASE = 0.94
WT_NEG_REWARD_FLOOR = 0.70
POST_GAME_LOG_COEFF = 0.08
POST_GAME_LOG_KNEE = 50.0

GROWTH_LINEAR_MAX = 40.0
GROWTH_MID_BASE = 42.0
GROWTH_MID_SLOPE = 0.28
GROWTH_RETAIL_MAX = 99.0
GROWTH_POST_BASE = 58.52
GROWTH_POST_SLOPE = 0.14

BOSS_DT_HP_BONUS = 0.012
BOSS_DT_OFF_BONUS = 0.006
BOSS_REWARD_BONUS_PCT = 25
ENEMY_EXP_EXP = 2.00
ENEMY_ZENNY_EXP = 1.60

SKILL_PWR_HALF_K = 220.0
MAGIC_INT_HALF_K = 200.0
HEAL_INT_HALF_K = 200.0
BREATH_HP_HALF_K = 1000.0
TURN_SPEED_MAX_BONUS_PCT = 20.0
OVERDRIVE_CAP_BONUS_PCT = 20.0
OVERDRIVE_SPELL_CRIT_BONUS_PCT = 4
OVERDRIVE_COMEBACK_BONUS_PCT = 6
OVERDRIVE_PARTY_EDGE_BONUS_PCT = 4
OVERDRIVE_BOSS_PRESSURE_MULT = 1.03
OVERDRIVE_GROWTH_BONUS_PCT = 6
DEFENSE_MULT_DAMP = 0.5

SPELL_CRIT_INT_DIV = 20
SPELL_CRIT_PHYS_SHARE_DIV = 4
SPELL_CRIT_MAX_NON_GUARANTEED = 75
SPELL_CRIT_MODERN_BONUS = 2
SPELL_CRIT_LUCKY_BONUS = 4
SPELL_CRIT_DAMAGE_PCT = 150

MAGIC_INT_SOFT_CAP = 200
MAGIC_INT_DIV = 400
HEAL_INT_SOFT_CAP = 200
SKILL_STAT_SOFT_CAP = 250
SKILL_PWR_DIV = 500
SKILL_AGI_HALF_DIV = 2
BREATH_HP_SOFT_CAP = 1200
CONSUMABLE_INT_SCALE_FACTOR = 2
RETAIL_POOL_REF_HP = 999
RETAIL_POOL_REF_AP = 999
EQUIP_REGEN_REF_HP = 500
EQUIP_REGEN_MAX = 999
CORE_STAT_HP_DIV = 4
OPPOSED_ANCHOR = 120
OPPOSED_STRENGTH_DIV = 220.0
TRIAGE_MAX_BONUS_PCT = 15
BREATH_DEF_WEIGHT = 4
DIFFICULTY_PACK_STEP_PCT = 6
DIFFICULTY_MAX_PCT = 124

HIT_AGI_SCALE = 16.0
EVADE_AGI_SCALE = 22.0
HIT_EVADE_AGI_ANCHOR = 30.0
HIT_LEVEL_STEP_DIV = 4
HIT_LEVEL_DELTA_LIMIT = 5
HIT_EVA_PENALTY_CAP = 18
HIT_MIN_PCT = 25
EVADE_MAX_PCT = 65
HIT_MODERN_BONUS = 2
HIT_LUCKY_BONUS = 4
EVADE_MODERN_BONUS = 2
EVADE_LUCKY_BONUS = 4
EVADE_OVERDRIVE_BONUS = 3
ENEMY_PHYS_OPPOSED_MAX = 100
ENEMY_MAGIC_OPPOSED_MAX = 112
REVIVE_CLASSIC_HIT_PCT = 75
STATUS_INT_ANCHOR = 60.0
STATUS_INT_DELTA_SCALE = 28.0
STATUS_MIN_PCT = 35
STATUS_MAX_PCT = 95
STATUS_MODERN_BONUS = 4
STATUS_LUCKY_BONUS = 7
BUFF_STEP_CAP_PCT = 50
BUFF_OVERDRIVE_BONUS_PCT = 10.0
BUFF_INT_HALF_K = 180.0
DEBUFF_CAP_NORMAL = -30
DEBUFF_CAP_BOSS = -22
BOSS_DEBUFF_BASE_FACTOR = 0.70
DEBUFF_INT_ANCHOR = 60.0
DRAIN_AP_CAP_SCALE = 0.5
COMEBACK_HP_DIV = 4

WEAK_BONUS_CAP_PCT = 160
UNDEAD_HOLY_BONUS_PCT = 8
DRAGON_SYNERGY_PCT = 6
ELEM_DEATH_BIT = 1 << 8

DIRECTOR_OFF = 0
DIRECTOR_GENTLE = 1
DIRECTOR_STANDARD = 2
DIRECTOR_AGGRESSIVE = 3


class Tier(IntEnum):
    NORMAL = 0
    SCRIPTED = 1
    MINI_BOSS = 2
    MAJOR_BOSS = 3
    SUPER_BOSS = 4


class CurveId(IntEnum):
    CLASSIC = 0
    BALANCED = 1
    DYNAMIC = 2
    TACTICAL = 3
    OVERDRIVE = 4
    GLASS_CANNON = 5
    ARCANE_SURGE = 6
    IRON_VANGUARD = 7
    CHAOS_TRIAL = 8


class DirectorPhase(IntEnum):
    DISABLED = 0
    CALIBRATING = 1
    STEADY = 2
    ESCALATING = 3
    RELIEF = 4
    COOLDOWN = 5


class BonusKind(IntEnum):
    OFFENSE = 0
    DEFENSE = 1
    MAGIC = 2
    HEAL = 3
    REGEN = 4


TIER_NAMES = ("Normal", "ScriptedEvent", "MiniBoss", "MajorBoss", "SuperBoss")
CURVE_NAMES = (
    "Classic",
    "Balanced",
    "Dynamic",
    "Tactical",
    "Overdrive",
    "GlassCannon",
    "ArcaneSurge",
    "IronVanguard",
    "ChaosTrial",
)
RNG_MODE_NAMES = ("Legacy", "ModernFair", "LuckyAssisted", "ModernXoshiro")
BOSS_MODE_NAMES = ("Native", "LevelMatched", "TieredBosses")
PACK_MODE_NAMES = ("Off", "Subtle", "Balanced", "Swarm", "Adaptive")
DIRECTOR_MODE_NAMES = ("Off", "Gentle", "Standard", "Aggressive")
PHASE_NAMES = ("Disabled", "Calibrating", "Steady", "Escalating", "Relief", "Cooldown")


def is_boss_tier(tier: int) -> bool:
    return tier in (Tier.MINI_BOSS, Tier.MAJOR_BOSS, Tier.SUPER_BOSS)


TIER_EXPONENTS: dict[int, tuple[float, float, float, float, float, float, float]] = {
    # (hp, ap, power, defense, agility, intelligence, ability)
    Tier.NORMAL: (1.08, 0.80, 0.86, 0.74, 0.50, 0.80, 0.40),
    Tier.SCRIPTED: (0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0),
    Tier.MINI_BOSS: (1.12, 0.84, 0.88, 0.76, 0.52, 0.83, 0.44),
    Tier.MAJOR_BOSS: (1.16, 0.86, 0.90, 0.78, 0.54, 0.85, 0.47),
    Tier.SUPER_BOSS: (1.20, 0.88, 0.92, 0.80, 0.56, 0.87, 0.50),
}


@dataclass(frozen=True)
class CurveProfile:
    skill_cap: float
    magic_cap: float
    heal_cap: float
    breath_cap: float
    crit_cap: float
    spell_crit_bonus: int
    comeback_peak: int
    party_edge: int
    opposed_min: int
    opposed_max: int
    boss_pressure: float
    post_table_exp: float
    player_growth_pct: int
    enemy_stat_mult: float
    enemy_reward_mult: float
    item_effect_mult: float
    weapon_effect_mult: float
    buff_max_bonus: float
    debuff_ratio_scale: float
    hit_evade_bias: int
    status_hit_bias: int
    stat_leverage_mult: float
    regen_mult: float
    percent_hp_bonus: int
    enemy_hp_mult: float
    enemy_def_mult: float
    turn_speed_cap: float
    reprisal_bias: int
    spell_crit_dmg_pct: int
    mechanics_rate_mult: float
    ap_cost_mult: float
    dragon_ap_mult: float
    formation_synergy_pct: int
    weakness_mult: float
    resistance_pen_pct: int
    status_resist_shift_pct: int


CURVE_PROFILES: tuple[CurveProfile, ...] = (
    # 0: Classic
    CurveProfile(
        28.0,
        32.0,
        30.0,
        28.0,
        12.0,
        0,
        0,
        4,
        85,
        118,
        1.00,
        1.00,
        100,
        1.00,
        1.00,
        1.00,
        1.00,
        20.0,
        0.20,
        0,
        0,
        0.90,
        1.00,
        0,
        1.00,
        1.00,
        20.0,
        0,
        150,
        1.00,
        1.00,
        1.00,
        0,
        1.00,
        0,
        0,
    ),
    # 1: Balanced
    CurveProfile(
        32.0,
        36.0,
        38.0,
        32.0,
        16.0,
        3,
        10,
        10,
        82,
        122,
        1.00,
        1.12,
        104,
        1.00,
        1.00,
        1.04,
        1.06,
        40.0,
        0.35,
        0,
        0,
        1.00,
        1.06,
        6,
        1.00,
        1.00,
        20.0,
        2,
        150,
        1.04,
        1.00,
        1.00,
        6,
        1.10,
        8,
        0,
    ),
    # 2: Dynamic
    CurveProfile(
        38.0,
        44.0,
        44.0,
        38.0,
        18.0,
        4,
        12,
        7,
        80,
        125,
        1.00,
        1.10,
        106,
        1.00,
        1.04,
        1.08,
        1.10,
        45.0,
        0.40,
        2,
        3,
        1.08,
        1.08,
        8,
        1.00,
        1.00,
        24.0,
        4,
        155,
        1.06,
        0.96,
        0.96,
        8,
        1.10,
        8,
        2,
    ),
    # 3: Tactical
    CurveProfile(
        36.0,
        42.0,
        42.0,
        36.0,
        14.0,
        2,
        8,
        6,
        78,
        128,
        1.04,
        1.14,
        102,
        1.03,
        1.08,
        1.10,
        1.14,
        50.0,
        0.48,
        -2,
        4,
        1.25,
        1.02,
        7,
        1.02,
        1.02,
        22.0,
        6,
        160,
        1.02,
        1.05,
        1.05,
        12,
        1.18,
        8,
        -4,
    ),
    # 4: Overdrive
    CurveProfile(
        65.0,
        75.0,
        70.0,
        58.0,
        22.0,
        8,
        18,
        10,
        84,
        126,
        1.06,
        1.06,
        112,
        1.05,
        1.12,
        1.20,
        1.25,
        55.0,
        0.45,
        4,
        6,
        1.12,
        1.18,
        12,
        1.05,
        1.00,
        30.0,
        10,
        165,
        1.10,
        0.88,
        0.88,
        10,
        1.14,
        14,
        4,
    ),
    # 5: GlassCannon
    CurveProfile(
        56.0,
        60.0,
        32.0,
        55.0,
        24.0,
        10,
        20,
        10,
        76,
        132,
        1.08,
        1.08,
        106,
        1.06,
        1.15,
        1.12,
        1.22,
        48.0,
        0.48,
        2,
        4,
        1.20,
        0.92,
        10,
        0.95,
        0.95,
        28.0,
        14,
        170,
        1.06,
        0.95,
        0.95,
        12,
        1.24,
        12,
        -2,
    ),
    # 6: ArcaneSurge
    CurveProfile(
        32.0,
        60.0,
        54.0,
        50.0,
        14.0,
        12,
        10,
        6,
        82,
        128,
        1.02,
        1.10,
        105,
        1.00,
        1.06,
        1.15,
        1.05,
        52.0,
        0.46,
        0,
        8,
        1.15,
        1.12,
        8,
        1.02,
        1.02,
        24.0,
        0,
        175,
        1.05,
        0.85,
        0.90,
        10,
        1.18,
        12,
        2,
    ),
    # 7: IronVanguard
    CurveProfile(
        40.0,
        42.0,
        58.0,
        44.0,
        14.0,
        2,
        14,
        7,
        86,
        118,
        1.01,
        1.12,
        104,
        1.00,
        1.10,
        1.20,
        1.12,
        48.0,
        0.42,
        2,
        2,
        1.05,
        1.22,
        8,
        1.05,
        1.04,
        18.0,
        8,
        145,
        1.06,
        0.94,
        0.92,
        14,
        1.10,
        6,
        6,
    ),
    # 8: ChaosTrial
    CurveProfile(
        58.0,
        64.0,
        52.0,
        52.0,
        26.0,
        11,
        22,
        8,
        74,
        136,
        1.06,
        1.10,
        108,
        1.05,
        1.18,
        1.18,
        1.22,
        55.0,
        0.50,
        -3,
        6,
        1.28,
        1.10,
        12,
        1.08,
        1.04,
        32.0,
        20,
        180,
        1.15,
        0.92,
        0.90,
        16,
        1.26,
        16,
        -5,
    ),
)


@dataclass(frozen=True)
class ScalingPresetSpec:
    name: str
    curve: CurveId
    difficulty_mode: str
    world_tier: int
    director_mode: int
    stat_pct: int
    regen_pct: int
    spell_crit_pct: int
    max_level: int
    boss_mode: int
    pack_mode: int
    ap_cost_pct: int
    dragon_ap_pct: int
    rng_mode: int  # 0=Legacy, 1=ModernFair, 2=LuckyAssisted, 3=ModernXoshiro


SCALING_PRESETS: tuple[ScalingPresetSpec, ...] = (
    ScalingPresetSpec(
        "Classic",
        CurveId.CLASSIC,
        "Off",
        0,
        DIRECTOR_OFF,
        0,
        0,
        0,
        99,
        BOSS_SCALING_NATIVE,
        ENEMY_PACK_OFF,
        100,
        100,
        0,
    ),
    ScalingPresetSpec(
        "Modern",
        CurveId.BALANCED,
        "Off",
        0,
        DIRECTOR_OFF,
        125,
        125,
        10,
        255,
        BOSS_SCALING_NATIVE,
        ENEMY_PACK_OFF,
        100,
        100,
        1,
    ),
    ScalingPresetSpec(
        "Challenge++",
        CurveId.DYNAMIC,
        "DragonTrial",
        4,
        DIRECTOR_STANDARD,
        125,
        100,
        10,
        255,
        BOSS_SCALING_TIERED,
        ENEMY_PACK_SUBTLE,
        100,
        100,
        1,
    ),
    ScalingPresetSpec(
        "Tactical",
        CurveId.TACTICAL,
        "DragonTrial",
        3,
        DIRECTOR_GENTLE,
        150,
        75,
        10,
        255,
        BOSS_SCALING_TIERED,
        ENEMY_PACK_BALANCED,
        100,
        100,
        3,
    ),
    ScalingPresetSpec(
        "Hardcore",
        CurveId.TACTICAL,
        "DragonTrial",
        6,
        DIRECTOR_AGGRESSIVE,
        100,
        50,
        5,
        255,
        BOSS_SCALING_TIERED,
        ENEMY_PACK_ADAPTIVE,
        125,
        125,
        3,
    ),
    ScalingPresetSpec(
        "Overdrive",
        CurveId.OVERDRIVE,
        "DragonTrial",
        5,
        DIRECTOR_STANDARD,
        175,
        150,
        15,
        255,
        BOSS_SCALING_TIERED,
        ENEMY_PACK_SWARM,
        100,
        100,
        2,
    ),
)


@dataclass(frozen=True)
class FormationSpec:
    id: int
    name: str
    weights: tuple[float, float, float]
    pwr_mult: float
    def_mult: float
    int_mult: float
    dmg_taken_mult: float
    agi_mult: float


# Exact retail target weights (s_BattleFullPartyTargetWeights) + 6 BoF3 formations.
FORMATIONS: tuple[FormationSpec, ...] = (
    FormationSpec(0, "Normal", (6.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0), 1.00, 1.00, 1.00, 1.00, 1.00),
    FormationSpec(1, "Attack", (10.0 / 16.0, 3.0 / 16.0, 3.0 / 16.0), 1.20, 0.85, 1.00, 1.00, 1.00),
    FormationSpec(2, "Defense", (6.0 / 16.0, 5.0 / 16.0, 5.0 / 16.0), 0.90, 1.25, 1.05, 0.75, 0.96),
    FormationSpec(3, "Chain", (8.0 / 16.0, 5.0 / 16.0, 3.0 / 16.0), 1.00, 0.95, 0.95, 1.00, 1.12),
    FormationSpec(4, "Magic", (6.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0), 0.96, 0.96, 0.98, 1.00, 1.02),
    FormationSpec(5, "Refuge", (8.0 / 16.0, 5.0 / 16.0, 3.0 / 16.0), 0.92, 1.08, 1.10, 0.92, 0.98),
)


# Exact retail g_LevelGrowth checkpoints {3,5,10,15,24,30,40,50,70,99} and tail averages.
LEVEL_CHECKPOINTS = (3, 5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255)
CHECKPOINT_IDX = {lv: i for i, lv in enumerate(LEVEL_CHECKPOINTS[:10])}

CHARACTERS = (
    # (name, hp, ap, pwr, def, agi, int, acc, eva, crit, growth_idx)
    ("Ryu", 25, 10, 14, 10, 9, 8, 94, 12, 8, 0),
    ("Nina", 20, 18, 8, 7, 10, 14, 92, 14, 5, 1),
    ("Garr", 32, 8, 18, 14, 6, 6, 90, 8, 7, 2),
    ("Teepo", 26, 12, 14, 10, 10, 9, 94, 12, 8, 3),
    ("Rei", 24, 10, 12, 9, 14, 9, 95, 18, 12, 4),
    ("Momo", 24, 15, 11, 9, 7, 13, 86, 10, 6, 5),
    ("Peco", 34, 10, 15, 13, 5, 5, 91, 9, 10, 6),
)

MASTERS = {
    "None": (0.0, 0.0, 0.0, 0.0, 0.0, 0.0),
    "Bunyan": (2.0, -3.0, 2.0, 1.0, 0.0, 0.0),
    "Mygas": (-1.0, 1.0, -1.0, -1.0, 0.0, 2.0),
    "Fahl": (4.0, -3.0, 1.0, 3.0, -1.0, -3.0),
    "Meryleep": (-1.0, 0.0, -1.0, -1.0, 2.0, 0.0),
    "Deis": (-3.0, 3.0, 1.0, -1.0, 1.0, 3.0),
    "Ladon": (-6.0, -6.0, 2.0, 2.0, 2.0, 2.0),
}

FORMS = {
    "Human": (1.00, 1.00, 1.00, 1.00, 1.00, 0, 0),
    "Whelp": (1.15, 1.25, 1.15, 1.00, 1.15, 4, 2),
    "Warrior": (1.25, 1.40, 1.30, 1.05, 1.20, 8, 5),
    "Myrmidon": (1.20, 1.45, 1.20, 1.25, 1.25, 10, 6),
    "Behemoth": (1.45, 1.50, 1.40, 0.85, 1.10, 10, 7),
    "Trygon": (1.30, 1.35, 1.25, 1.15, 1.35, 12, 8),
    "Tiamat": (1.35, 1.40, 1.35, 1.10, 1.45, 14, 9),
    "Pygmy": (1.10, 1.20, 1.10, 1.30, 1.20, 6, 3),
    "Kaiser": (1.40, 1.55, 1.45, 1.30, 1.45, 16, 10),
}

RETAIL_GROWTH = (
    # Ryu
    (
        (5, 1, 2, 1, 2, 3),
        (12, 7, 5, 4, 3, 9),
        (36, 25, 17, 15, 7, 23),
        (55, 45, 30, 25, 13, 39),
        (109, 78, 64, 48, 24, 68),
        (148, 105, 89, 65, 29, 85),
        (207, 143, 132, 90, 41, 117),
        (248, 173, 157, 108, 49, 141),
        (282, 195, 176, 121, 65, 157),
        (308, 217, 195, 136, 83, 177),
    ),
    # Nina
    (
        (3, 7, 1, 3, 0, 4),
        (10, 15, 4, 5, 3, 8),
        (28, 38, 14, 12, 9, 25),
        (46, 64, 24, 19, 15, 38),
        (75, 114, 40, 34, 25, 71),
        (101, 148, 51, 47, 32, 98),
        (135, 206, 63, 62, 44, 137),
        (158, 251, 71, 73, 54, 165),
        (184, 279, 82, 88, 71, 191),
        (203, 303, 93, 104, 89, 213),
    ),
    # Garr
    (
        (9, 0, 5, 5, 0, 1),
        (18, 0, 9, 9, 0, 6),
        (50, 6, 30, 21, 5, 12),
        (81, 9, 46, 32, 7, 20),
        (138, 17, 84, 62, 14, 33),
        (178, 21, 112, 84, 18, 43),
        (240, 29, 154, 112, 25, 58),
        (282, 31, 186, 137, 33, 69),
        (318, 37, 210, 155, 43, 79),
        (354, 47, 232, 173, 52, 93),
    ),
    # Teepo
    (
        (5, 2, 3, 1, 1, 3),
        (14, 9, 7, 4, 2, 9),
        (38, 28, 19, 16, 7, 25),
        (62, 49, 34, 27, 11, 42),
        (115, 86, 67, 52, 25, 74),
        (153, 118, 93, 72, 32, 92),
        (212, 156, 135, 97, 45, 122),
        (253, 186, 160, 115, 57, 146),
        (287, 208, 179, 128, 73, 162),
        (313, 230, 198, 143, 91, 182),
    ),
    # Rei
    (
        (7, 2, 3, 2, 1, 3),
        (16, 6, 8, 4, 3, 8),
        (41, 12, 24, 17, 10, 20),
        (65, 18, 36, 28, 18, 29),
        (107, 39, 61, 47, 28, 45),
        (135, 47, 80, 59, 37, 60),
        (177, 62, 105, 81, 52, 81),
        (209, 72, 125, 99, 64, 97),
        (236, 85, 144, 117, 83, 112),
        (259, 102, 163, 133, 107, 125),
    ),
    # Momo
    (
        (5, 4, 3, 0, 1, 6),
        (11, 7, 6, 4, 3, 10),
        (30, 25, 18, 15, 6, 30),
        (51, 41, 31, 23, 11, 43),
        (92, 79, 59, 41, 18, 86),
        (121, 98, 74, 53, 23, 116),
        (172, 128, 104, 73, 33, 165),
        (204, 155, 126, 86, 41, 195),
        (230, 176, 145, 98, 52, 220),
        (250, 197, 166, 114, 65, 247),
    ),
    # Peco
    (
        (7, 2, 3, 1, 1, 0),
        (25, 11, 12, 8, 2, 3),
        (58, 24, 28, 20, 5, 8),
        (89, 35, 45, 31, 9, 14),
        (164, 67, 79, 61, 14, 22),
        (218, 89, 102, 85, 17, 30),
        (293, 114, 137, 108, 22, 37),
        (346, 137, 165, 128, 26, 44),
        (389, 164, 197, 158, 30, 52),
        (418, 185, 218, 182, 38, 53),
    ),
)

RETAIL_TAIL49 = (
    (1.2245, 0.8980, 0.7755, 0.5714, 0.6939, 0.7347),
    (0.9184, 1.0612, 0.4490, 0.6327, 0.7143, 0.9796),
    (1.4694, 0.3265, 0.9388, 0.7347, 0.3878, 0.4898),
    (1.2245, 0.8980, 0.7755, 0.5714, 0.6939, 0.7347),
    (1.0204, 0.6122, 0.7755, 0.6939, 0.8776, 0.5714),
    (0.9388, 0.8571, 0.8163, 0.5714, 0.4898, 1.0612),
    (1.4694, 0.9796, 1.0816, 1.1020, 0.2449, 0.1837),
)

ENEMIES = (
    # (name, tier, base_lvl, hp, ap, pwr, def, agi, intel, acc, eva, exp, zenny, spell, breath, is_undead)
    ("Goblin", Tier.NORMAL, 2, 24, 0, 12, 6, 6, 4, 82, 4, 6, 8, 8, 10, False),
    ("Eye Goo", Tier.NORMAL, 4, 48, 12, 18, 9, 9, 10, 84, 6, 12, 14, 12, 14, False),
    ("Orc", Tier.NORMAL, 10, 155, 20, 36, 18, 16, 14, 88, 6, 48, 45, 18, 22, False),
    ("Bolt Lord", Tier.NORMAL, 24, 420, 80, 74, 34, 32, 42, 91, 9, 210, 160, 34, 38, False),
    ("Nightmare", Tier.NORMAL, 38, 980, 160, 118, 52, 48, 72, 94, 12, 540, 380, 50, 56, True),
    ("Dodai", Tier.SCRIPTED, 5, 180, 40, 18, 14, 12, 12, 85, 5, 100, 100, 14, 16, False),
    ("Beyd", Tier.SCRIPTED, 12, 260, 40, 32, 18, 16, 16, 86, 6, 150, 120, 16, 18, False),
    ("Nina_Script", Tier.SCRIPTED, 14, 220, 90, 26, 14, 20, 34, 88, 8, 120, 100, 22, 24, False),
    ("Torast", Tier.MINI_BOSS, 8, 380, 40, 36, 18, 14, 16, 88, 6, 160, 140, 20, 22, False),
    ("Contest Garr", Tier.MINI_BOSS, 18, 980, 90, 68, 32, 22, 26, 90, 8, 620, 520, 28, 32, False),
    ("Sample 1", Tier.MINI_BOSS, 32, 2100, 240, 104, 48, 36, 56, 92, 10, 1600, 1200, 44, 48, True),
    ("Chimera", Tier.MINI_BOSS, 36, 2650, 280, 118, 54, 44, 68, 93, 12, 2100, 1500, 50, 54, False),
    (
        "Goo Titan",
        Tier.MINI_BOSS,
        38,
        3100,
        220,
        128,
        60,
        38,
        62,
        92,
        10,
        2400,
        1800,
        52,
        56,
        False,
    ),
    ("Nue", Tier.MAJOR_BOSS, 6, 420, 60, 44, 20, 18, 22, 90, 8, 180, 150, 24, 28, False),
    (
        "Balio&Sunder",
        Tier.MAJOR_BOSS,
        16,
        1100,
        160,
        72,
        34,
        28,
        38,
        92,
        10,
        700,
        600,
        34,
        38,
        False,
    ),
    ("Stallion", Tier.MAJOR_BOSS, 20, 1550, 200, 84, 38, 34, 46, 92, 11, 1050, 850, 38, 42, False),
    ("Gazer", Tier.MAJOR_BOSS, 24, 2100, 260, 98, 44, 36, 54, 93, 11, 1500, 1150, 42, 46, False),
    ("Mikba", Tier.MAJOR_BOSS, 28, 2800, 320, 118, 52, 40, 64, 93, 12, 2400, 1800, 46, 50, False),
    ("Elder", Tier.MAJOR_BOSS, 34, 3800, 440, 140, 62, 48, 82, 94, 13, 4100, 2800, 50, 54, False),
    (
        "Dragon Lord",
        Tier.SUPER_BOSS,
        38,
        18000,
        520,
        154,
        70,
        54,
        92,
        94,
        14,
        5400,
        3400,
        52,
        56,
        False,
    ),
    ("Myria", Tier.SUPER_BOSS, 40, 20000, 600, 162, 74, 56, 98, 95, 14, 6500, 4000, 54, 58, False),
    (
        "Goo King",
        Tier.SUPER_BOSS,
        42,
        5900,
        720,
        166,
        78,
        60,
        112,
        95,
        16,
        7500,
        5000,
        60,
        64,
        False,
    ),
    (
        "ArchMage",
        Tier.SUPER_BOSS,
        45,
        6800,
        999,
        178,
        86,
        68,
        132,
        95,
        16,
        9000,
        6000,
        66,
        72,
        False,
    ),
    (
        "Berserker",
        Tier.SUPER_BOSS,
        45,
        7600,
        600,
        198,
        88,
        64,
        88,
        96,
        14,
        9200,
        6200,
        62,
        68,
        False,
    ),
    ("Drak", Tier.SUPER_BOSS, 48, 8400, 900, 192, 92, 70, 124, 96, 16, 11000, 7500, 70, 76, False),
)

ABILITY_ARCHETYPES = (
    # (name, kind, base_val, is_aoe, elem_mod_pct, is_dragon)
    ("ElemT1_Single", "magic", 45, False, 100, False),
    ("ElemT2_Single", "magic", 85, False, 100, False),
    ("ElemT3_Single", "magic", 140, False, 100, False),
    ("ElemT4_Single", "magic", 210, False, 100, False),
    ("ElemT3_AoE", "magic", 112, True, 100, False),
    ("Elem_Weak150", "magic", 160, False, 150, False),
    ("Elem_Resist50", "magic", 160, False, 50, False),
    ("Elem_Immune0", "magic", 160, False, 0, False),
    ("PhysSkill", "phys", 125, False, 100, False),
    ("BreathDragon", "breath", 130, True, 100, True),
    ("DragonFormStrike", "dragon", 190, False, 100, True),
    ("Heal", "heal", 150, False, 100, False),
    ("Revive", "revive", 100, False, 100, False),
    ("Buff_PwrUp", "buff", 20, False, 100, False),
    ("Debuff_DefDown", "debuff", -20, False, 100, False),
    ("StatusInflict", "status", 70, False, 100, False),
    ("ItemDamage", "item_dmg", 120, False, 100, False),
    ("ItemHeal", "item_heal", 150, False, 100, False),
    ("WeaponProc", "weapon_proc", 120, False, 100, False),
)

# ---------------------------------------------------------------------------
# Exact scalar & vectorized scaling_math.h primitives
# ---------------------------------------------------------------------------


def llround_scalar(x: float) -> int:
    """Exact match for C++ std::llround (half away from zero)."""
    return int(np.copysign(np.floor(abs(x) + 0.5), x)) if x != 0.0 else 0


def llround_vec(x: np.ndarray) -> np.ndarray:
    """Vectorized match for C++ std::llround (half away from zero)."""
    return (np.sign(x) * np.floor(np.abs(x) + 0.5)).astype(np.int64)


def scale_pct_round_pos(
    value: int | np.ndarray, pct: int | np.ndarray, cap: int
) -> int | np.ndarray:
    if isinstance(value, np.ndarray) or isinstance(pct, np.ndarray):
        v = np.asarray(value, dtype=np.int64)
        p = np.asarray(pct, dtype=np.int64)
        out = np.where(p <= 0, 1, np.clip((v * p + 50) // 100, 1, cap))
        return np.where(v <= 0, v, out)
    if value <= 0:
        return value
    if pct <= 0:
        return 1
    if pct == PERCENT:
        return min(value, cap)
    scaled = (value * pct + 50) // 100
    return max(1, min(scaled, cap))


def apply_party_factor(sym_val: int | np.ndarray, factor: int | np.ndarray) -> int | np.ndarray:
    if isinstance(sym_val, np.ndarray) or isinstance(factor, np.ndarray):
        sv = np.asarray(sym_val, dtype=np.int64)
        fc = np.asarray(factor, dtype=np.int64)
        out = np.where(fc <= 0, 0, (sv * fc + 50) // 100)
        return np.where((sv <= 0) | (fc == PERCENT), sv, out)
    if sym_val <= 0 or factor == PERCENT:
        return sym_val
    if factor <= 0:
        return 0
    return (sym_val * factor + 50) // 100


def eval_effective_growth_level(lvl: float) -> float:
    if lvl <= GROWTH_LINEAR_MAX:
        return lvl + ENEMY_LEVEL_ANCHOR
    if lvl <= GROWTH_RETAIL_MAX:
        return GROWTH_MID_BASE + GROWTH_MID_SLOPE * (lvl - GROWTH_LINEAR_MAX)
    return GROWTH_POST_BASE + GROWTH_POST_SLOPE * (lvl - GROWTH_RETAIL_MAX)


def eval_hyperbolic_cap(
    raw: float | np.ndarray, max_cap: float, half_k: float
) -> float | np.ndarray:
    if isinstance(raw, np.ndarray):
        return np.where(
            (raw > 0.0) & (max_cap > 0.0) & (half_k > 0.0), max_cap * (raw / (raw + half_k)), 0.0
        )
    if raw <= 0.0 or max_cap <= 0.0 or half_k <= 0.0:
        return 0.0
    return max_cap * (raw / (raw + half_k))


def eval_stage_curve_vec(
    x: np.ndarray, k1: float, k2: float, mid_boost: float, mid_exp: float, late_exp: float
) -> np.ndarray:
    span = k2 - k1
    u = np.clip((x - k1) / span, 0.0, 1.0)
    mid_val = k1 + span * (u + mid_boost * np.power(u, mid_exp))
    f2 = k1 + span * (1.0 + mid_boost)
    s2 = 1.0 + mid_boost * mid_exp
    v = np.maximum(0.0, (x - k2) / k2)
    late_val = f2 + (s2 * k2 / late_exp) * (np.power(1.0 + v, late_exp) - 1.0)
    out = np.where(x <= k1, x, np.where(x <= k2, mid_val, late_val))
    return np.where(x > 0.0, out, 0.0)


def eval_effective_stat_vec(raw: np.ndarray, soft_cap: int, curve_id: int) -> np.ndarray:
    r = np.asarray(raw, dtype=np.int64)
    if curve_id == CurveId.CLASSIC:
        excess = np.maximum(0, r - soft_cap)
        return np.where(r <= 0, 0, np.where(r <= soft_cap, r, soft_cap + (excess * 50) // 100))
    base = float(soft_cap) if soft_cap > 0 else 200.0
    if curve_id in (CurveId.DYNAMIC, CurveId.OVERDRIVE):
        k1, k2 = base * 0.35, base * 1.25
        mb = 0.28 if curve_id == CurveId.OVERDRIVE else 0.16
        me, le = 1.45, 0.60
    else:
        k1, k2 = base * 0.40, base * 1.25
        mb, me, le = 0.08, 1.35, 0.58
    curved = eval_stage_curve_vec(r.astype(np.float64), k1, k2, mb, me, le)
    return np.where(r > 0, llround_vec(curved), 0)


def eval_effective_stat(raw: int, soft_cap: int, curve_id: int) -> int:
    return int(eval_effective_stat_vec(np.array([raw], dtype=np.int64), soft_cap, curve_id)[0])


def heroic_boost_active(curve_id: int, overdrive: bool) -> bool:
    return overdrive and curve_id != CurveId.OVERDRIVE


def eval_dt_progression(tier: int, party_avg_level: int, max_level: int) -> float:
    if (
        tier <= WORLD_TIER_NEUTRAL
        or party_avg_level <= MAX_LEVEL_RETAIL
        or max_level <= MAX_LEVEL_RETAIL
    ):
        return 1.0
    t_frac = min(tier, WORLD_TIER_MAX) / float(WORLD_TIER_MAX)
    over = float(party_avg_level - MAX_LEVEL_RETAIL)
    return 1.0 + POST_GAME_LOG_COEFF * np.log(1.0 + over / POST_GAME_LOG_KNEE) * t_frac


def eval_world_tier_profile(
    raw_tier: int, party_avg_level: int = 1, max_level: int = MAX_LEVEL_RETAIL
) -> dict[str, float | int]:
    t = max(WORLD_TIER_MIN, min(WORLD_TIER_MAX, raw_tier))
    if t == 0:
        return {
            "tier": 0,
            "hp": 1.0,
            "ap": 1.0,
            "core": 1.0,
            "def": 1.0,
            "agi": 1.0,
            "ability": 1.0,
            "exp": 1.0,
            "zenny": 1.0,
            "pack_delta": 0,
            "rate_bonus": 0,
        }
    if t > 0:
        e = float(t)
        p = eval_dt_progression(t, party_avg_level, max_level)
        sp = float(np.sqrt(p))
        return {
            "tier": t,
            "hp": float(WT_POS_HP_BASE**e) * p,
            "ap": float(WT_POS_AP_BASE**e) * sp,
            "core": float(WT_POS_CORE_BASE**e) * sp,
            "def": float(WT_POS_DEF_BASE**e),
            "agi": float(WT_POS_AGI_BASE**e),
            "ability": float(WT_POS_ABILITY_BASE**e) * sp,
            "exp": float(WT_POS_EXP_BASE**e),
            "zenny": float(WT_POS_ZENNY_BASE**e),
            "pack_delta": t // WT_POS_PACK_DIV,
            "rate_bonus": t * WT_POS_RATE_PER_TIER,
        }
    u = float(-t)
    core = float(WT_NEG_CORE_BASE**u)
    rew = max(WT_NEG_REWARD_FLOOR, float(WT_NEG_REWARD_BASE**u))
    return {
        "tier": t,
        "hp": float(WT_NEG_HP_BASE**u),
        "ap": core,
        "core": core,
        "def": core,
        "agi": float(WT_NEG_AGI_BASE**u),
        "ability": core,
        "exp": rew,
        "zenny": rew,
        "pack_delta": -max(1, (-t + 1) // 2),
        "rate_bonus": 0,
    }


def eval_dt_coupling(world_tier: int, curve_id: int) -> tuple[int, float, float, float]:
    """Return (growth_bonus_pct, heal_item_mult, buff_dt_bonus_pct, regen_dt_mult)."""
    if world_tier <= WORLD_TIER_NEUTRAL:
        return 0, 1.0, 0.0, 1.0
    pos = min(world_tier, WORLD_TIER_MAX)
    adj = 0.85 if curve_id == CurveId.CLASSIC else 1.0
    return (
        min(4, pos // 4),
        1.0 + min(0.24, 0.015 * pos) * adj,
        min(12.0, 0.75 * pos) * adj,
        1.0 + min(0.20, 0.02 * pos),
    )


def party_edge_pct(setting_pct: int) -> int:
    mag = abs(setting_pct)
    if mag == 0:
        return 0
    return min(PARTY_EDGE_MAX_PCT, (mag * PARTY_EDGE_MAX_PCT + 50) // 100)


def effective_party_edge(curve_id: int, setting_pct: int, overdrive: bool) -> int:
    if setting_pct == 0:
        return 0
    return CURVE_PROFILES[curve_id].party_edge + (
        OVERDRIVE_PARTY_EDGE_BONUS_PCT if heroic_boost_active(curve_id, overdrive) else 0
    )


def eval_curve_factor(
    amount: int | np.ndarray, factor: float | np.ndarray, ceiling: int
) -> int | np.ndarray:
    if isinstance(amount, np.ndarray) or isinstance(factor, np.ndarray):
        a = np.asarray(amount, dtype=np.int64)
        scaled = a.astype(np.float64) * np.asarray(factor, dtype=np.float64)
        rounded = np.clip(llround_vec(scaled), 1, ceiling)
        return np.where(a <= 0, a, rounded)
    if amount <= 0 or factor <= 0.0:
        return amount if amount <= 0 else 0
    scaled = float(amount) * factor
    if scaled >= float(ceiling):
        return ceiling
    return max(1, min(ceiling, llround_scalar(scaled)))


def eval_bounded_stat_bonus_vec(
    raw_stat: np.ndarray,
    soft_cap: int,
    max_bonus_pct: float,
    half_k: float,
    setting_pct: int,
    is_party: bool,
    curve_id: int,
    overdrive: bool = False,
) -> np.ndarray:
    r = np.asarray(raw_stat, dtype=np.int64)
    if setting_pct == 0 or max_bonus_pct <= 0.0 or half_k <= 0.0:
        return np.full_like(r, PERCENT)
    eff = eval_effective_stat_vec(r, soft_cap, curve_id).astype(np.float64)
    cap_pct = max_bonus_pct + (
        OVERDRIVE_CAP_BONUS_PCT if heroic_boost_active(curve_id, overdrive) else 0.0
    )
    mag_factor = min(abs(float(setting_pct)) / float(PERCENT), MAX_SETTING_FACTOR_HYP)
    delta = llround_vec(eval_hyperbolic_cap(eff, cap_pct, half_k) * mag_factor)
    sym_pct = PERCENT + delta if setting_pct > 0 else np.maximum(10, PERCENT - delta)
    if not is_party:
        return sym_pct
    edge = effective_party_edge(curve_id, setting_pct, overdrive)
    return apply_party_factor(sym_pct, PERCENT + edge) if edge > 0 else sym_pct


def eval_opposed_factor_vec(
    atk_stat: np.ndarray, def_stat: np.ndarray, scaling_pct: int, curve_id: int
) -> np.ndarray:
    a = np.asarray(atk_stat, dtype=np.int64)
    d = np.asarray(def_stat, dtype=np.int64)
    if scaling_pct == 0:
        return np.full_like(a, PERCENT)
    prof = CURVE_PROFILES[curve_id]
    eff_a = eval_effective_stat_vec(a, MAGIC_INT_SOFT_CAP, curve_id).astype(np.float64)
    eff_d = eval_effective_stat_vec(d, MAGIC_INT_SOFT_CAP, curve_id).astype(np.float64)
    ratio = (eff_a + OPPOSED_ANCHOR) / (eff_d + OPPOSED_ANCHOR)
    mag = min(1.0, abs(float(scaling_pct)) / OPPOSED_STRENGTH_DIV)
    sign = 1.0 if scaling_pct > 0 else -1.0
    weighted = np.power(np.maximum(ratio, 1e-9), sign * mag)
    pct = np.clip(llround_vec(weighted * float(PERCENT)), prof.opposed_min, prof.opposed_max)
    return np.where((a <= 0) | (d <= 0), PERCENT, pct)


def eval_triage_urgency_vec(hp: np.ndarray, max_hp: np.ndarray) -> np.ndarray:
    h = np.asarray(hp, dtype=np.int64)
    m = np.asarray(max_hp, dtype=np.int64)
    safe_m = np.maximum(m, 1).astype(np.float64)
    deficit = 1.0 - (2.0 * h.astype(np.float64)) / safe_m
    bonus = np.clip(
        llround_vec(float(TRIAGE_MAX_BONUS_PCT) * deficit * deficit), 0, TRIAGE_MAX_BONUS_PCT
    )
    return np.where((m <= 0) | (h <= 0) | (h * 2 >= m), PERCENT, PERCENT + bonus)


def eval_true_hit_above_half_vec(pct: np.ndarray) -> np.ndarray:
    p = np.clip(pct, 0, PERCENT)
    inv = PERCENT - p
    hi = PERCENT - ((inv * inv + 25) // 50)
    return np.where(p > 50, hi, p)


def eval_phys_hit_vec(
    raw_acc: np.ndarray,
    atk_agi: np.ndarray,
    def_agi: np.ndarray,
    def_eva: np.ndarray,
    atk_lvl: np.ndarray,
    def_lvl: np.ndarray,
    is_party: bool,
    rng_mode: int,
    curve_id: int,
) -> np.ndarray:
    prof = CURVE_PROFILES[curve_id]
    base = np.clip(raw_acc, 1, PERCENT)
    agi_sum = np.maximum(0, atk_agi) + np.maximum(0, def_agi) + HIT_EVADE_AGI_ANCHOR
    agi_delta = llround_vec(HIT_AGI_SCALE * prof.stat_leverage_mult * (atk_agi - def_agi) / agi_sum)
    lvl_delta = np.where(
        (atk_lvl > 0) & (def_lvl > 0),
        np.clip(
            np.trunc((atk_lvl - def_lvl) / HIT_LEVEL_STEP_DIV).astype(np.int64),
            -HIT_LEVEL_DELTA_LIMIT,
            HIT_LEVEL_DELTA_LIMIT,
        ),
        0,
    )
    def_pen = np.minimum(HIT_EVA_PENALTY_CAP, np.maximum(0, def_eva) // 2)
    modern = rng_mode == 1
    lucky = rng_mode == 2
    bias = prof.hit_evade_bias if is_party else 0
    rbonus = (HIT_LUCKY_BONUS if lucky else (HIT_MODERN_BONUS if modern else 0)) if is_party else 0
    raw = np.clip(base + agi_delta + lvl_delta - def_pen + rbonus + bias, HIT_MIN_PCT, PERCENT)
    return eval_true_hit_above_half_vec(raw) if (is_party and (modern or lucky)) else raw


def eval_phys_evade_vec(
    raw_eva: np.ndarray,
    atk_agi: np.ndarray,
    def_agi: np.ndarray,
    atk_acc: np.ndarray,
    is_party: bool,
    rng_mode: int,
    curve_id: int,
    overdrive: bool,
) -> np.ndarray:
    prof = CURVE_PROFILES[curve_id]
    base = np.clip(raw_eva, 0, PERCENT)
    agi_sum = np.maximum(0, def_agi) + np.maximum(0, atk_agi) + HIT_EVADE_AGI_ANCHOR
    agi_delta = llround_vec(
        EVADE_AGI_SCALE * prof.stat_leverage_mult * (def_agi - atk_agi) / agi_sum
    )
    acc_gap = np.where((atk_acc > 0) & (atk_acc < PERCENT), (PERCENT - atk_acc) // 2, 0)
    modern = rng_mode == 1
    lucky = rng_mode == 2
    bias = prof.hit_evade_bias if is_party else 0
    rbonus = (
        (EVADE_LUCKY_BONUS if lucky else (EVADE_MODERN_BONUS if modern else 0)) if is_party else 0
    )
    od_bonus = (
        EVADE_OVERDRIVE_BONUS if (is_party and heroic_boost_active(curve_id, overdrive)) else 0
    )
    floor_eva = np.where(base > 0, np.maximum(1, base // 2), 0)
    return np.clip(base + agi_delta + acc_gap + rbonus + od_bonus + bias, floor_eva, EVADE_MAX_PCT)


def eval_status_hit_vec(
    base_hit: int,
    atk_int: np.ndarray,
    def_int: np.ndarray,
    resistance_pct: int,
    is_party: bool,
    rng_mode: int,
    curve_id: int,
) -> np.ndarray:
    if resistance_pct <= 0:
        return np.zeros_like(atk_int, dtype=np.int64)
    prof = CURVE_PROFILES[curve_id]
    base = float(max(0, min(PERCENT, base_hit))) * (
        float(max(0, min(PERCENT, resistance_pct))) / 100.0
    )
    int_sum = np.maximum(0, atk_int) + np.maximum(0, def_int) + STATUS_INT_ANCHOR
    int_delta = STATUS_INT_DELTA_SCALE * prof.stat_leverage_mult * (atk_int - def_int) / int_sum
    modern = rng_mode == 1
    lucky = rng_mode == 2
    bias = float(prof.status_hit_bias) if is_party else 0.0
    rbonus = (
        float(STATUS_LUCKY_BONUS if lucky else (STATUS_MODERN_BONUS if modern else 0))
        if is_party
        else 0.0
    )
    pct = np.clip(llround_vec(base + int_delta + rbonus + bias), STATUS_MIN_PCT, STATUS_MAX_PCT)
    if is_party and (modern or lucky):
        pct = np.clip(eval_true_hit_above_half_vec(pct), STATUS_MIN_PCT, STATUS_MAX_PCT)
    return pct


def eval_stat_change_vec(
    delta: int,
    atk_int: np.ndarray,
    def_int: np.ndarray,
    is_boss_target: bool,
    curve_id: int,
    overdrive: bool,
    world_tier: int,
) -> np.ndarray:
    prof = CURVE_PROFILES[curve_id]
    _, _, dt_buff_bonus, _ = eval_dt_coupling(world_tier, curve_id)
    if delta > 0:
        max_b = (
            prof.buff_max_bonus
            + dt_buff_bonus
            + (BUFF_OVERDRIVE_BONUS_PCT if heroic_boost_active(curve_id, overdrive) else 0.0)
        )
        b_pct = eval_hyperbolic_cap(
            np.maximum(0, atk_int).astype(np.float64), max_b, BUFF_INT_HALF_K
        )
        max_step = max(delta, min(BUFF_STEP_CAP_PCT, (delta * 3) // 2))
        scaled = llround_vec(float(delta) * (1.0 + b_pct / 100.0))
        return np.clip(scaled, delta, max_step)
    cap_neg = DEBUFF_CAP_BOSS if is_boss_target else DEBUFF_CAP_NORMAL
    int_sum = np.maximum(0, atk_int) + np.maximum(0, def_int) + DEBUFF_INT_ANCHOR
    ratio = (atk_int - def_int) / int_sum
    factor = np.maximum(0.5, 1.0 + prof.debuff_ratio_scale * ratio)
    boss_base = BOSS_DEBUFF_BASE_FACTOR if is_boss_target else 1.0
    mag = np.maximum(1, llround_vec(float(-delta) * boss_base * factor))
    return np.clip(-mag, cap_neg, -1)


def eval_spell_crit_vec(
    base_pct: int,
    caster_int: np.ndarray,
    target_int: np.ndarray,
    phys_crit: np.ndarray,
    curve_id: int,
    rng_bonus: int,
    overdrive: bool,
) -> np.ndarray:
    prof = CURVE_PROFILES[curve_id]
    eff_int = eval_effective_stat_vec(caster_int, MAGIC_INT_SOFT_CAP, curve_id)
    raw = (
        base_pct
        + eff_int // SPELL_CRIT_INT_DIV
        + np.maximum(0, phys_crit) // SPELL_CRIT_PHYS_SHARE_DIV
    )
    opposed_pct = eval_opposed_factor_vec(caster_int, target_int, PERCENT, curve_id)
    opposed = scale_pct_round_pos(raw, opposed_pct, PERCENT)
    edge = effective_party_edge(curve_id, PERCENT, overdrive)
    chance = apply_party_factor(opposed, PERCENT + edge)
    chance = (
        chance
        + rng_bonus
        + prof.spell_crit_bonus
        + (OVERDRIVE_SPELL_CRIT_BONUS_PCT if heroic_boost_active(curve_id, overdrive) else 0)
    )
    return np.clip(chance, 1, SPELL_CRIT_MAX_NON_GUARANTEED)


def eval_formation_bonus_pct(
    formation_id: int, slot: int, is_party: bool, kind: BonusKind, curve_id: int
) -> int:
    if not is_party or curve_id == CurveId.CLASSIC or formation_id <= 0:
        return PERCENT
    syn = CURVE_PROFILES[curve_id].formation_synergy_pct
    if syn <= 0:
        return PERCENT
    half = max(1, syn // 2)
    delta = 0
    if formation_id == 1 and kind == BonusKind.OFFENSE and slot == 0:
        delta = syn
    elif formation_id == 2 and kind == BonusKind.DEFENSE:
        delta = -min(half, 50)
    elif formation_id == 3 and kind == BonusKind.OFFENSE:
        delta = half
    elif (
        formation_id == 4
        and kind == BonusKind.MAGIC
        or formation_id == 5
        and slot == 2
        and kind in (BonusKind.HEAL, BonusKind.REGEN)
    ):
        delta = syn
    return PERCENT + delta


def eval_elemental_property_scale_pct(
    elem_mod_pct: int, is_party: bool, is_undead: bool, is_dragon: bool, curve_id: int
) -> int:
    if not is_party or curve_id == CurveId.CLASSIC or elem_mod_pct <= 0:
        return PERCENT
    prof = CURVE_PROFILES[curve_id]
    mult = PERCENT
    if elem_mod_pct > PERCENT and prof.weakness_mult > 1.0:
        mult = max(
            PERCENT, min(WEAK_BONUS_CAP_PCT, llround_scalar(float(PERCENT) * prof.weakness_mult))
        )
    elif elem_mod_pct < PERCENT and prof.resistance_pen_pct > 0:
        mult += prof.resistance_pen_pct
    if is_undead and prof.weakness_mult > 1.0:
        mult += UNDEAD_HOLY_BONUS_PCT
    if is_dragon and prof.formation_synergy_pct > 0:
        mult += DRAGON_SYNERGY_PCT
    return mult


def scale_element_resistance_rate(
    rate: int, elem_mask: int, is_party_target: bool, is_boss_target: bool, curve_id: int
) -> int:
    if curve_id == CurveId.CLASSIC or rate <= 0 or rate >= PERCENT:
        return rate
    if is_boss_target and (elem_mask & ELEM_DEATH_BIT) != 0:
        return rate
    shift = CURVE_PROFILES[curve_id].status_resist_shift_pct
    if shift == 0:
        return rate
    delta = -shift if is_party_target else shift
    return max(1, min(PERCENT, rate + delta))


def scale_power_law(
    value: int, target_level: int, base_level: int, exp: float, ceiling: int
) -> int:
    if value <= 0 or target_level <= 0 or base_level <= 0:
        return value
    ratio = eval_effective_growth_level(float(target_level)) / eval_effective_growth_level(
        float(base_level)
    )
    raw = float(value) * (ratio**exp)
    if raw >= float(ceiling):
        return ceiling
    if raw <= 1.0:
        return 1
    return max(1, min(ceiling, llround_scalar(raw)))


def effective_tier(tier: int, boss_mode: int) -> tuple[int, bool]:
    if tier == Tier.SCRIPTED:
        return Tier.SCRIPTED, True
    if not is_boss_tier(tier):
        return Tier.NORMAL, False
    if boss_mode == BOSS_SCALING_NATIVE:
        return tier, True
    if boss_mode == BOSS_SCALING_MATCHED:
        return Tier.NORMAL, False
    return tier, False


def scale_enemy(
    enemy: tuple, target_lvl: int, curve_id: int, world_tier: int, boss_mode: int, overdrive: bool
) -> dict[str, int]:
    (
        _,
        tier,
        base_lvl,
        hp,
        ap,
        pwr,
        df,
        agi,
        intel,
        acc,
        eva,
        exp_v,
        zen_v,
        spell,
        breath,
        is_undead,
    ) = enemy
    eff_t, skip_lvl = effective_tier(tier, boss_mode)
    boss = is_boss_tier(eff_t) or (is_boss_tier(tier) and tier != Tier.SCRIPTED)
    prof = CURVE_PROFILES[curve_id]
    wt = eval_world_tier_profile(world_tier, target_lvl, MAX_LEVEL_UNLOCKED)
    exps = TIER_EXPONENTS[eff_t]

    def one(val: int, kind: str, exp_v_stat: float, cap: int) -> int:
        if val <= 0 or tier == Tier.SCRIPTED:
            return val
        lvl_chg = (not skip_lvl) and base_lvl > 0 and target_lvl > 0 and target_lvl != base_lvl
        if not lvl_chg and world_tier == 0:
            return val
        base_mult = 1.0
        if lvl_chg:
            ratio = eval_effective_growth_level(float(target_lvl)) / eval_effective_growth_level(
                float(base_lvl)
            )
            base_mult *= float(ratio**exp_v_stat)
        if world_tier != 0:
            boss_dt = 1.0
            if boss and boss_mode == BOSS_SCALING_TIERED and world_tier > 0:
                if kind == "hp":
                    boss_dt = 1.0 + BOSS_DT_HP_BONUS * min(world_tier, WORLD_TIER_MAX)
                elif kind in ("pwr", "int"):
                    boss_dt = 1.0 + BOSS_DT_OFF_BONUS * min(world_tier, WORLD_TIER_MAX)
            wt_k = {
                "hp": "hp",
                "ap": "ap",
                "pwr": "core",
                "def": "def",
                "agi": "agi",
                "int": "core",
            }[kind]
            base_mult *= float(wt[wt_k]) * boss_dt
        sm = prof.enemy_stat_mult
        if kind == "hp":
            sm *= prof.enemy_hp_mult
        elif kind == "def":
            sm = (1.0 + DEFENSE_MULT_DAMP * (prof.enemy_stat_mult - 1.0)) * prof.enemy_def_mult
        base_mult *= sm
        plan = ScalingPlan(
            base_value=val,
            outcome=OutcomeKind.STAT,
            is_party=False,
            enemy_stats_scaled=False,
            min_floor=1,
            max_ceiling=cap,
        )
        if base_mult != 1.0:
            plan = plan.with_base_tier(base_mult)
        if boss and (lvl_chg or world_tier > 0) and kind in ("hp", "pwr", "int"):
            press = prof.boss_pressure * (
                OVERDRIVE_BOSS_PRESSURE_MULT if heroic_boost_active(curve_id, overdrive) else 1.0
            )
            if press > 1.0:
                plan = plan.with_boss_pressure(press)
        return ScalingSystem.resolve_once(plan)

    untouched = tier == Tier.SCRIPTED or (is_boss_tier(tier) and boss_mode == BOSS_SCALING_NATIVE)
    return {
        "hp": one(hp, "hp", exps[0], ENEMY_HP_CAP),
        "ap": one(ap, "ap", exps[1], ENEMY_AP_CAP),
        "pwr": one(pwr, "pwr", exps[2], BATTLE_STAT_CAP),
        "def": one(df, "def", exps[3], BATTLE_STAT_CAP),
        "agi": one(agi, "agi", exps[4], BATTLE_STAT_CAP),
        "int": one(intel, "int", exps[5], BATTLE_STAT_CAP),
        "level": base_lvl if untouched else target_lvl,
        "acc": acc,
        "eva": eva,
        "spell": spell,
        "breath": breath,
        "is_undead": int(is_undead),
        "tier": int(tier),
        "base_lvl": base_lvl,
        "exp": exp_v,
        "zenny": zen_v,
    }


def scale_enemy_ability(
    val: int,
    enemy: dict[str, int],
    target_lvl: int,
    curve_id: int,
    world_tier: int,
    boss_mode: int,
    overdrive: bool,
) -> int:
    tier = enemy["tier"]
    if val <= 0 or tier == Tier.SCRIPTED:
        return val
    eff_t, skip_lvl = effective_tier(tier, boss_mode)
    out = val
    scaled = (
        (not skip_lvl)
        and enemy["base_lvl"] > 0
        and target_lvl > 0
        and target_lvl != enemy["base_lvl"]
    )
    if scaled:
        out = scale_power_law(
            out, target_lvl, enemy["base_lvl"], TIER_EXPONENTS[eff_t][6], DAMAGE_CAP_UNCAPPED
        )
    if world_tier != 0:
        wt = eval_world_tier_profile(world_tier, target_lvl, MAX_LEVEL_UNLOCKED)
        out = int(eval_curve_factor(out, float(wt["ability"]), DAMAGE_CAP_UNCAPPED))
    return out


def build_party_stats(
    char_spec: tuple, master_name: str, form_name: str, lvl: int
) -> dict[str, int]:
    _, b_hp, b_ap, b_pwr, b_def, b_agi, b_int, acc, eva, crit, gi = char_spec
    ci = CHECKPOINT_IDX[min(lvl, 99)]
    cum = RETAIL_GROWTH[gi][ci]
    tail = RETAIL_TAIL49[gi]
    m = MASTERS[master_name]
    f = FORMS[form_name]
    over = float(max(0, lvl - 99))
    lv = float(min(lvl, 99))
    m_lvls = min(30.0, max(0.0, lv - 8.0)) + over * 0.25

    hp = max(20.0, float(b_hp + cum[0]) + max(1.0, tail[0]) * over + m[0] * m_lvls) * f[0]
    ap = max(12.0, float(b_ap + cum[1]) + tail[1] * over + m[1] * m_lvls)
    pwr = max(6.0, float(b_pwr + cum[2]) + tail[2] * over + m[2] * m_lvls) * f[1]
    df = max(4.0, float(b_def + cum[3]) + tail[3] * over + m[3] * m_lvls) * f[2]
    agi = max(4.0, float(b_agi + cum[4]) + tail[4] * over + m[4] * m_lvls) * f[3]
    intel = max(4.0, float(b_int + cum[5]) + tail[5] * over + m[5] * m_lvls) * f[4]

    return {
        "max_hp": min(9999, llround_scalar(hp)),
        "max_ap": min(9999, llround_scalar(ap)),
        "power": min(999, llround_scalar(pwr + 14.0 + lv * 1.65 + over * 0.40)),
        "defense": min(999, llround_scalar(df + 10.0 + lv * 1.25 + over * 0.30)),
        "agility": min(999, llround_scalar(agi + 2.0 + lv * 0.16)),
        "intelligence": min(999, llround_scalar(intel + 4.0 + lv * 0.25)),
        "level": lvl,
        "acc": acc,
        "eva": eva,
        "crit": crit,
        "ap_init": f[5],
        "ap_turn": f[6],
    }


def compute_reinforcements(pack_mode: int, world_tier: int) -> int:
    if pack_mode == ENEMY_PACK_OFF:
        return 0
    if pack_mode == ENEMY_PACK_ADAPTIVE:
        return min(ENEMY_PACK_SWARM, max(0, world_tier) // WT_POS_PACK_DIV) if world_tier > 0 else 0
    return min(pack_mode, 7)


# ---------------------------------------------------------------------------
# Deferred composable ScalingSystem / ScalingPlan (1:1 mirror of scaling_system.h)
# ---------------------------------------------------------------------------


class ScalingDomain:
    NONE = 0
    BASE_TIER = 1 << 0
    BOSS_PRESSURE = 1 << 1
    STAT_AXIS = 1 << 2
    CURVE_EDGE = 1 << 3
    FORMATION = 1 << 4
    ELEMENTAL = 1 << 5
    TRIAGE = 1 << 6
    CRIT = 1 << 7
    ECONOMY_CURVE = 1 << 8
    DIFFICULTY_BONUS = 1 << 9


class OutcomeKind:
    DAMAGE = 0
    HEAL = 1
    ABSORBED_ELEMENT = 2
    RESTORE_AP = 3
    ECONOMY = 4
    REWARD = 5
    STAT = 6
    REGEN = 7
    HAZARD = 8


@dataclass(frozen=True)
class ScalingContext:
    curve: int = 0
    world_tier: int = 0
    boss_scaling_mode: int = 0
    overdrive_scaling: bool = False
    extra_edge_pct: int = 0
    comeback_pct: int = 0
    party_avg_level: int = 0
    max_level: int = 99
    formation: int = 0
    magic_int_scaling: int = 0
    skill_pwr_scaling: int = 0
    healing_int_scaling: int = 0
    monster_level_scaling: int = 0


@dataclass(frozen=True)
class ScalingPlan:
    base_value: int = 0
    outcome: int = OutcomeKind.DAMAGE
    is_party: bool = False
    enemy_stats_scaled: bool = False
    base_tier_mult: float = 1.0
    boss_pressure_mult: float = 1.0
    stat_ratio_mult: float = 1.0
    curve_edge_mult: float = 1.0
    formation_mult: float = 1.0
    elemental_mult: float = 1.0
    triage_mult: float = 1.0
    crit_mult: float = 1.0
    economy_curve_mult: float = 1.0
    difficulty_bonus_mult: float = 1.0
    flat_bonus: int = 0
    min_floor: int = 1
    max_ceiling: int = DAMAGE_CAP_UNCAPPED
    applied_domains: int = 0

    def _with_slot(self, domain: int, field_name: str, mult: float) -> ScalingPlan:
        if (self.applied_domains & domain) != 0 or mult < 0.0:
            return self
        return ScalingPlan(
            **{
                **self.__dict__,
                field_name: float(mult),
                "applied_domains": self.applied_domains | domain,
            }
        )

    def with_base_tier(self, mult: float) -> ScalingPlan:
        if self.outcome == OutcomeKind.ABSORBED_ELEMENT or self.enemy_stats_scaled:
            return self
        return self._with_slot(ScalingDomain.BASE_TIER, "base_tier_mult", mult)

    def with_boss_pressure(self, mult: float) -> ScalingPlan:
        if self.outcome == OutcomeKind.ABSORBED_ELEMENT or self.enemy_stats_scaled:
            return self
        return self._with_slot(ScalingDomain.BOSS_PRESSURE, "boss_pressure_mult", mult)

    def with_stat_axis(self, mult: float) -> ScalingPlan:
        if self.outcome == OutcomeKind.ABSORBED_ELEMENT:
            return self
        return self._with_slot(ScalingDomain.STAT_AXIS, "stat_ratio_mult", mult)

    def with_curve_edge(self, mult: float) -> ScalingPlan:
        if self.outcome == OutcomeKind.ABSORBED_ELEMENT:
            return self
        return self._with_slot(ScalingDomain.CURVE_EDGE, "curve_edge_mult", mult)

    def with_formation(self, mult: float) -> ScalingPlan:
        if self.outcome == OutcomeKind.ABSORBED_ELEMENT:
            return self
        return self._with_slot(ScalingDomain.FORMATION, "formation_mult", mult)

    def with_elemental(self, mult: float) -> ScalingPlan:
        return self._with_slot(ScalingDomain.ELEMENTAL, "elemental_mult", mult)

    def with_triage(self, mult: float) -> ScalingPlan:
        if not self.is_party or self.outcome != OutcomeKind.HEAL:
            return self
        return self._with_slot(ScalingDomain.TRIAGE, "triage_mult", mult)

    def with_crit(self, mult: float) -> ScalingPlan:
        if self.outcome != OutcomeKind.DAMAGE:
            return self
        return self._with_slot(ScalingDomain.CRIT, "crit_mult", mult)

    def with_economy_curve(self, mult: float) -> ScalingPlan:
        if self.outcome != OutcomeKind.ECONOMY:
            return self
        return self._with_slot(ScalingDomain.ECONOMY_CURVE, "economy_curve_mult", mult)

    def with_difficulty_bonus(self, mult: float) -> ScalingPlan:
        if self.outcome != OutcomeKind.REWARD:
            return self
        return self._with_slot(ScalingDomain.DIFFICULTY_BONUS, "difficulty_bonus_mult", mult)

    def with_flat_bonus(self, bonus: int) -> ScalingPlan:
        return ScalingPlan(**{**self.__dict__, "flat_bonus": int(bonus)})

    def with_clamp(self, floor_val: int, ceil_val: int) -> ScalingPlan:
        return ScalingPlan(
            **{**self.__dict__, "min_floor": int(floor_val), "max_ceiling": int(ceil_val)}
        )


class ScalingSystem:
    @staticmethod
    def should_route_to_heal(outcome: int) -> bool:
        return outcome in (OutcomeKind.HEAL, OutcomeKind.RESTORE_AP)

    @staticmethod
    def resolve_once(plan: ScalingPlan) -> int:
        if plan.base_value == 0 and plan.flat_bonus == 0:
            return 0
        negative = plan.base_value < 0
        ceiling = plan.max_ceiling if plan.max_ceiling > 0 else DAMAGE_CAP_UNCAPPED
        abs_base = float(abs(plan.base_value))
        product = (
            abs_base
            * plan.base_tier_mult
            * plan.boss_pressure_mult
            * plan.stat_ratio_mult
            * plan.curve_edge_mult
            * plan.formation_mult
            * plan.elemental_mult
            * plan.triage_mult
            * plan.crit_mult
            * plan.economy_curve_mult
            * plan.difficulty_bonus_mult
            + float(plan.flat_bonus)
        )
        if not np.isfinite(product) or product <= 0.0:
            return 0
        if product >= float(ceiling):
            return -ceiling if negative else ceiling
        # Match std::llround halfway-away-from-zero semantics for positive product.
        rounded = max(plan.min_floor, min(ceiling, int(np.floor(product + 0.5))))
        return -rounded if negative else rounded


# ---------------------------------------------------------------------------
# 1. Exact parity check against docs/simulations/scaling_matrix.csv
# ---------------------------------------------------------------------------


def _arr(val: int) -> np.ndarray:
    return np.array([val], dtype=np.int64)


def _eval_item_dmg(
    src_mult: float, atk_stat: int, def_int: int, prof: CurveProfile, k_mod: int, cid: int, od: bool
) -> int:
    b_pct = int(
        eval_bounded_stat_bonus_vec(
            _arr(atk_stat),
            MAGIC_INT_SOFT_CAP,
            prof.magic_cap,
            MAGIC_INT_HALF_K,
            k_mod,
            True,
            cid,
            od,
        )[0]
    )
    od_m = OVERDRIVE_BOSS_PRESSURE_MULT if heroic_boost_active(cid, od) else 1.0
    stat_mult = (b_pct / float(PERCENT)) * src_mult * od_m
    opp = int(eval_opposed_factor_vec(_arr(atk_stat), _arr(def_int), k_mod, cid)[0])
    opp_mult = opp / float(PERCENT)
    plan = (
        ScalingPlan(
            base_value=120,
            outcome=OutcomeKind.DAMAGE,
            is_party=True,
            min_floor=1,
            max_ceiling=DAMAGE_CAP_UNCAPPED,
        )
        .with_stat_axis(stat_mult)
        .with_curve_edge(opp_mult)
    )
    return ScalingSystem.resolve_once(plan)


def _eval_item_heal(
    src_mult: float,
    max_hp: int,
    user_int: int,
    prof: CurveProfile,
    k_mod: int,
    cid: int,
    dt_heal: float,
    triage: int,
    od: bool = False,
) -> int:
    stat_mult = 1.0
    if max_hp > RETAIL_POOL_REF_HP:
        stat_mult *= float(np.sqrt(max_hp / float(RETAIL_POOL_REF_HP)))
    ib = int(
        eval_bounded_stat_bonus_vec(
            _arr(user_int),
            HEAL_INT_SOFT_CAP,
            prof.heal_cap,
            HEAL_INT_HALF_K * CONSUMABLE_INT_SCALE_FACTOR,
            k_mod,
            False,
            cid,
            False,
        )[0]
    )
    stat_mult *= ib / float(PERCENT)
    edge = effective_party_edge(cid, k_mod, od)
    if edge > 0:
        stat_mult *= (PERCENT + edge) / float(PERCENT)
    plan = (
        ScalingPlan(
            base_value=150,
            outcome=OutcomeKind.HEAL,
            is_party=True,
            min_floor=1,
            max_ceiling=DAMAGE_CAP_UNCAPPED,
        )
        .with_stat_axis(stat_mult)
        .with_curve_edge(src_mult * dt_heal)
        .with_triage(triage / float(PERCENT))
    )
    return ScalingSystem.resolve_once(plan)


def verify_csv_parity(csv_path: Path) -> tuple[int, int, float]:
    char_map = {c[0]: c for c in CHARACTERS}
    enemy_map = {e[0]: e for e in ENEMIES}
    curve_map = {n: i for i, n in enumerate(CURVE_NAMES)}
    boss_map = {n: i for i, n in enumerate(BOSS_MODE_NAMES)}
    rng_map = {n: i for i, n in enumerate(RNG_MODE_NAMES)}

    max_int_drift = 0
    max_float_drift = 0.0
    rows_checked = 0
    k_mod = 125

    with csv_path.open("r", encoding="utf-8", newline="") as fh:
        for row in csv.DictReader(fh):
            rows_checked += 1
            cid = curve_map[row["curve"]]
            od = row["overdrive"] == "1"
            bm = boss_map[row["boss_mode"]]
            rm = rng_map[row["rng_mode"]]
            wt = int(row["world_tier"])
            lvl = int(row["level"])
            ch = char_map[row["character"]]
            en_t = enemy_map[row["enemy"]]
            prof = CURVE_PROFILES[cid]
            is_boss = is_boss_tier(en_t[1])

            p = build_party_stats(ch, row["master"], row["form"], lvl)
            e = scale_enemy(en_t, lvl, cid, wt, bm, od)

            # Vectorized size-1 calls matching scaling_math.h exactly
            p_hit = int(
                eval_phys_hit_vec(
                    _arr(p["acc"]),
                    _arr(p["agility"]),
                    _arr(e["agi"]),
                    _arr(e["eva"]),
                    _arr(lvl),
                    _arr(e["level"]),
                    True,
                    rm,
                    cid,
                )[0]
            )
            p_eva = int(
                eval_phys_evade_vec(
                    _arr(p["eva"]),
                    _arr(e["agi"]),
                    _arr(p["agility"]),
                    _arr(e["acc"]),
                    True,
                    rm,
                    cid,
                    od,
                )[0]
            )
            revive_hit = 100
            status_hit = int(
                eval_status_hit_vec(
                    70, _arr(p["intelligence"]), _arr(e["int"]), 100, True, rm, cid
                )[0]
            )

            atk_p = p["power"] + p["agility"] // SKILL_AGI_HALF_DIV
            def_e = e["def"] + e["agi"] // BREATH_DEF_WEIGHT
            phys_b = eval_bounded_stat_bonus_vec(
                _arr(atk_p),
                SKILL_STAT_SOFT_CAP,
                prof.skill_cap,
                SKILL_PWR_HALF_K,
                k_mod,
                True,
                cid,
                od,
            )
            p_phys_opp = int(eval_opposed_factor_vec(_arr(atk_p), _arr(def_e), k_mod, cid)[0])
            p_phys = ScalingSystem.resolve_once(
                ScalingPlan(
                    base_value=max(1, p["power"] - e["def"]),
                    outcome=OutcomeKind.DAMAGE,
                    is_party=True,
                    min_floor=1,
                    max_ceiling=DAMAGE_CAP_UNCAPPED,
                )
                .with_stat_axis(int(phys_b[0]) / float(PERCENT))
                .with_curve_edge(p_phys_opp / float(PERCENT))
            )

            mag_b = eval_bounded_stat_bonus_vec(
                _arr(p["intelligence"]),
                MAGIC_INT_SOFT_CAP,
                prof.magic_cap,
                MAGIC_INT_HALF_K,
                k_mod,
                True,
                cid,
                od,
            )
            p_mag_base = 26 + lvl * 2 + p["intelligence"] // 2
            p_mag_opp = int(
                eval_opposed_factor_vec(_arr(p["intelligence"]), _arr(e["int"]), k_mod, cid)[0]
            )
            p_magic = ScalingSystem.resolve_once(
                ScalingPlan(
                    base_value=p_mag_base,
                    outcome=OutcomeKind.DAMAGE,
                    is_party=True,
                    min_floor=1,
                    max_ceiling=DAMAGE_CAP_UNCAPPED,
                )
                .with_stat_axis(int(mag_b[0]) / float(PERCENT))
                .with_curve_edge(p_mag_opp / float(PERCENT))
            )

            e_atk_p = e["pwr"] + e["agi"] // SKILL_AGI_HALF_DIV
            p_def_p = p["defense"] + p["agility"] // BREATH_DEF_WEIGHT
            e_phys_base = max(1, e["pwr"] - (p["defense"] * 3) // 4)
            e_phys_opp = min(
                ENEMY_PHYS_OPPOSED_MAX,
                int(eval_opposed_factor_vec(_arr(e_atk_p), _arr(p_def_p), k_mod, cid)[0]),
            )
            e_phys = ScalingSystem.resolve_once(
                ScalingPlan(
                    base_value=e_phys_base,
                    outcome=OutcomeKind.DAMAGE,
                    is_party=False,
                    enemy_stats_scaled=True,
                    min_floor=1,
                    max_ceiling=DAMAGE_CAP_UNCAPPED,
                ).with_stat_axis(e_phys_opp / float(PERCENT))
            )

            e_eff_t, e_skip_lvl = effective_tier(Tier(e["tier"]), bm)
            e_lvl_m = 1.0
            if (not e_skip_lvl) and e["base_lvl"] > 0 and lvl > 0 and lvl != e["base_lvl"]:
                e_lvl_m = float(
                    (
                        eval_effective_growth_level(float(lvl))
                        / eval_effective_growth_level(float(e["base_lvl"]))
                    )
                    ** TIER_EXPONENTS[e_eff_t][6]
                )
            e_wt_m = float(eval_world_tier_profile(wt, lvl, MAX_LEVEL_UNLOCKED)["ability"])
            e_sp_opp = min(
                ENEMY_MAGIC_OPPOSED_MAX,
                int(
                    eval_opposed_factor_vec(_arr(e["int"]), _arr(p["intelligence"]), k_mod, cid)[0]
                ),
            )
            e_spell = ScalingSystem.resolve_once(
                ScalingPlan(
                    base_value=e["spell"],
                    outcome=OutcomeKind.DAMAGE,
                    is_party=False,
                    enemy_stats_scaled=True,
                    min_floor=1,
                    max_ceiling=DAMAGE_CAP_UNCAPPED,
                ).with_stat_axis(e_lvl_m * e_wt_m * (e_sp_opp / float(PERCENT)))
            )
            e_hit = max(e_phys, e_spell)

            base_heal = 150 if lvl >= 40 else (80 if lvl >= 15 else 30)
            _, dt_heal, _, dt_regen = eval_dt_coupling(wt, cid)
            h_b = int(
                eval_bounded_stat_bonus_vec(
                    _arr(p["intelligence"]),
                    HEAL_INT_SOFT_CAP,
                    prof.heal_cap,
                    HEAL_INT_HALF_K,
                    k_mod,
                    True,
                    cid,
                    od,
                )[0]
            )
            triage = int(eval_triage_urgency_vec(_arr(p["max_hp"] // 3), _arr(p["max_hp"]))[0])
            heal_amt = ScalingSystem.resolve_once(
                ScalingPlan(
                    base_value=base_heal,
                    outcome=OutcomeKind.HEAL,
                    is_party=True,
                    min_floor=1,
                    max_ceiling=DAMAGE_CAP_UNCAPPED,
                )
                .with_stat_axis(h_b / float(PERCENT))
                .with_curve_edge(dt_heal)
                .with_triage(triage / float(PERCENT))
            )

            it_d = _eval_item_dmg(
                prof.item_effect_mult, p["intelligence"], e["int"], prof, k_mod, cid, od
            )
            wp_d = _eval_item_dmg(
                prof.weapon_effect_mult,
                max(p["intelligence"], p["power"] // 2),
                e["int"],
                prof,
                k_mod,
                cid,
                od,
            )
            it_h = _eval_item_heal(
                prof.item_effect_mult,
                p["max_hp"],
                p["intelligence"],
                prof,
                k_mod,
                cid,
                dt_heal,
                triage,
                od,
            )
            ar_h = _eval_item_heal(
                prof.item_effect_mult,
                p["max_hp"],
                p["intelligence"],
                prof,
                k_mod,
                cid,
                dt_heal,
                triage,
                od,
            )

            buff_d = int(
                eval_stat_change_vec(10, _arr(p["intelligence"]), _arr(0), False, cid, od, wt)[0]
            )
            debuff_d = int(
                eval_stat_change_vec(
                    -20, _arr(p["intelligence"]), _arr(e["int"]), is_boss, cid, od, wt
                )[0]
            )
            sc_rng = (
                SPELL_CRIT_LUCKY_BONUS if rm == 2 else (SPELL_CRIT_MODERN_BONUS if rm == 1 else 0)
            )
            sp_crit = int(
                eval_spell_crit_vec(
                    8, _arr(p["intelligence"]), _arr(e["int"]), _arr(p["crit"]), cid, sc_rng, od
                )[0]
            )

            if (
                p["max_hp"] <= RETAIL_POOL_REF_HP
                and cid == CurveId.CLASSIC
                and wt <= WORLD_TIER_NEUTRAL
            ):
                regen_amt = 100
            else:
                r_fac = prof.regen_mult * dt_regen
                if p["max_hp"] > EQUIP_REGEN_REF_HP:
                    r_fac *= float(np.sqrt(p["max_hp"] / float(EQUIP_REGEN_REF_HP)))
                regen_amt = int(eval_curve_factor(100, r_fac, EQUIP_REGEN_MAX))

            heroic = heroic_boost_active(cid, od)
            pct_hp = (
                100
                if cid == CurveId.CLASSIC
                else int(
                    scale_pct_round_pos(
                        100,
                        PERCENT
                        + prof.percent_hp_bonus
                        + (OVERDRIVE_COMEBACK_BONUS_PCT if heroic else 0),
                        DAMAGE_CAP_UNCAPPED,
                    )
                )
            )
            growth_pct = (
                prof.player_growth_pct
                + (OVERDRIVE_GROWTH_BONUS_PCT if heroic else 0)
                + eval_dt_coupling(wt, cid)[0]
            )

            expected_ints = {
                "p_hp": p["max_hp"],
                "p_ap": p["max_ap"],
                "e_hp": e["hp"],
                "e_pwr": e["pwr"],
                "e_def": e["def"],
                "p_phys": p_phys,
                "p_magic": p_magic,
                "e_hit": e_hit,
                "p_hit": p_hit,
                "p_eva": p_eva,
                "revive_hit": revive_hit,
                "status_hit": status_hit,
                "heal_amt": heal_amt,
                "item_dmg": it_d,
                "item_heal": it_h,
                "weapon_eff_dmg": wp_d,
                "armor_eff_heal": ar_h,
                "buff_delta": buff_d,
                "debuff_delta": debuff_d,
                "spell_crit_pct": sp_crit,
                "regen_amt": regen_amt,
                "pct_hp_dmg": pct_hp,
                "player_growth_pct": growth_pct,
            }
            for col, py_val in expected_ints.items():
                drift = abs(py_val - int(row[col]))
                if drift > max_int_drift:
                    max_int_drift = drift
                    if drift > 0:
                        raise AssertionError(
                            f"Parity mismatch row {rows_checked} ({row['section']}/{row['curve']}/{row['enemy']}/L{lvl}) col={col}: py={py_val} csv={row[col]}"
                        )

            p_htk = float(e["hp"]) / float(max(1, max(p_phys, p_magic)))
            e_htk = float(p["max_hp"]) / float(max(1, e_hit))
            heal_pct = (100.0 * float(heal_amt)) / float(max(1, p["max_hp"]))
            for col, py_f in (("p_htk", p_htk), ("e_htk", e_htk), ("heal_pct", heal_pct)):
                # scaling_matrix.csv prints floats with setprecision(2).
                drift_f = abs(round(py_f, 2) - float(row[col]))
                max_float_drift = max(max_float_drift, drift_f)

    assert max_int_drift == 0, f"Expected 0 int drift, got {max_int_drift}"
    assert max_float_drift <= 0.01 + 1e-9, f"Float rounding drift too high: {max_float_drift}"
    return rows_checked, max_int_drift, max_float_drift


# ---------------------------------------------------------------------------
# 2. Vectorized 210 slot permutations x 6 formations x 9 curves x 6 presets
# ---------------------------------------------------------------------------


def build_party_tensor(lvl: int) -> dict[str, np.ndarray]:
    """Return arrays shaped [7] for base character stats at level lvl (Human, no master)."""
    rows = [build_party_stats(c, "None", "Human", lvl) for c in CHARACTERS]
    return {k: np.array([r[k] for r in rows], dtype=np.int64) for k in rows[0]}


def simulate_all_permutations() -> tuple[pl.DataFrame, pl.DataFrame, dict[str, float]]:
    """Run vectorized P(7,3)=210 x 6 formations x 9 curves x 6 presets sweep."""
    perms = np.array(list(itertools.permutations(range(7), 3)), dtype=np.int64)  # [210, 3]
    perm_names = ["-".join(CHARACTERS[i][0] for i in row) for row in perms]
    combo_names = ["-".join(CHARACTERS[i][0] for i in sorted(row)) for row in perms]

    fm_weights = np.array([f.weights for f in FORMATIONS], dtype=np.float64)  # [6, 3]
    fm_pwr = np.array([f.pwr_mult for f in FORMATIONS], dtype=np.float64)
    fm_def = np.array([f.def_mult for f in FORMATIONS], dtype=np.float64)
    fm_int = np.array([f.int_mult for f in FORMATIONS], dtype=np.float64)
    fm_dtk = np.array([f.dmg_taken_mult for f in FORMATIONS], dtype=np.float64)
    fm_agi = np.array([f.agi_mult for f in FORMATIONS], dtype=np.float64)

    base_lvl = 50
    p7 = build_party_tensor(base_lvl)
    myria_t = ENEMIES[20]
    goo_king_t = ENEMIES[21]
    records: list[dict[str, object]] = []
    # Also collect preset-level curve matrix for SVD conditioning check.
    svd_rows: list[list[float]] = []

    for preset in SCALING_PRESETS:
        mod_pct = preset.stat_pct if preset.stat_pct > 0 else 0
        for cid in range(len(CURVE_NAMES)):
            prof = CURVE_PROFILES[cid]
            en = scale_enemy(myria_t, base_lvl, cid, preset.world_tier, preset.boss_mode, False)
            gk = scale_enemy(goo_king_t, base_lvl, cid, preset.world_tier, preset.boss_mode, False)
            reinf = compute_reinforcements(preset.pack_mode, preset.world_tier)
            pack_count = 1 + reinf
            pack_diff_pct = min(DIFFICULTY_MAX_PCT, PERCENT + reinf * DIFFICULTY_PACK_STEP_PCT)

            # Broadcast [210, 6, 3]
            hp = p7["max_hp"][perms][:, None, :].astype(np.float64)
            pwr = p7["power"][perms][:, None, :].astype(np.float64) * fm_pwr[None, :, None]
            df = p7["defense"][perms][:, None, :].astype(np.float64) * fm_def[None, :, None]
            agi = p7["agility"][perms][:, None, :].astype(np.float64) * fm_agi[None, :, None]
            intel = p7["intelligence"][perms][:, None, :].astype(np.float64) * fm_int[None, :, None]
            acc = p7["acc"][perms][:, None, :]
            eva = p7["eva"][perms][:, None, :]
            crit = p7["crit"][perms][:, None, :]

            # Slot-dependent formation synergy curves [6, 3]
            off_syn = np.array(
                [
                    [
                        eval_formation_bonus_pct(f.id, s, True, BonusKind.OFFENSE, cid) / 100.0
                        for s in range(3)
                    ]
                    for f in FORMATIONS
                ]
            )
            def_syn = np.array(
                [
                    [
                        eval_formation_bonus_pct(f.id, s, True, BonusKind.DEFENSE, cid) / 100.0
                        for s in range(3)
                    ]
                    for f in FORMATIONS
                ]
            )
            mag_syn = np.array(
                [
                    [
                        eval_formation_bonus_pct(f.id, s, True, BonusKind.MAGIC, cid) / 100.0
                        for s in range(3)
                    ]
                    for f in FORMATIONS
                ]
            )
            heal_syn = np.array(
                [
                    [
                        eval_formation_bonus_pct(f.id, s, True, BonusKind.HEAL, cid) / 100.0
                        for s in range(3)
                    ]
                    for f in FORMATIONS
                ]
            )

            pwr_i = llround_vec(pwr)
            df_i = llround_vec(df)
            agi_i = llround_vec(agi)
            int_i = llround_vec(intel)

            # Physical damage [210, 6, 3]
            atk_p = pwr_i + agi_i // SKILL_AGI_HALF_DIV
            def_e = np.full_like(atk_p, en["def"] + en["agi"] // BREATH_DEF_WEIGHT)
            phys_raw = np.maximum(1, pwr_i - en["def"])
            phys_b = eval_bounded_stat_bonus_vec(
                atk_p, SKILL_STAT_SOFT_CAP, prof.skill_cap, SKILL_PWR_HALF_K, mod_pct, True, cid
            )
            phys_opp = eval_opposed_factor_vec(atk_p, def_e, mod_pct, cid)
            p_phys = scale_pct_round_pos(
                scale_pct_round_pos(phys_raw, phys_b, DAMAGE_CAP_UNCAPPED),
                phys_opp,
                DAMAGE_CAP_UNCAPPED,
            )
            p_phys = np.maximum(1.0, p_phys.astype(np.float64) * off_syn[None, :, :])

            # Magic T4 single-target damage [210, 6, 3]
            mag_b = eval_bounded_stat_bonus_vec(
                int_i, MAGIC_INT_SOFT_CAP, prof.magic_cap, MAGIC_INT_HALF_K, mod_pct, True, cid
            )
            mag_opp = eval_opposed_factor_vec(int_i, np.full_like(int_i, en["int"]), mod_pct, cid)
            p_mag = scale_pct_round_pos(
                scale_pct_round_pos(np.full_like(int_i, 210), mag_b, DAMAGE_CAP_UNCAPPED),
                mag_opp,
                DAMAGE_CAP_UNCAPPED,
            )
            p_mag = np.maximum(1.0, p_mag.astype(np.float64) * mag_syn[None, :, :])

            # Elemental weakness payoff vs resist penalty (mean across archetypes)
            weak_pct = eval_elemental_property_scale_pct(150, True, False, False, cid) / 100.0
            res_pct = eval_elemental_property_scale_pct(50, True, False, False, cid) / 100.0
            spell_crit_pct = eval_spell_crit_vec(
                preset.spell_crit_pct,
                int_i,
                np.full_like(int_i, en["int"]),
                crit,
                cid,
                SPELL_CRIT_LUCKY_BONUS
                if preset.rng_mode == 2
                else (SPELL_CRIT_MODERN_BONUS if preset.rng_mode == 1 else 0),
                False,
            )
            crit_mult = 1.0 + (spell_crit_pct / 100.0) * ((prof.spell_crit_dmg_pct - 100) / 100.0)
            p_mag_eff = p_mag * crit_mult

            # Squad DPR & HTK against Myria [210, 6]
            best_member_dpr = np.maximum(p_phys, p_mag_eff)
            squad_dpr = np.sum(best_member_dpr, axis=2)
            p_htk = float(en["hp"]) / np.maximum(1.0, squad_dpr)

            # Enemy incoming damage & TTD per member [210, 6, 3]
            e_phys_base = np.maximum(1, en["pwr"] - (df_i * 3) // 4)
            e_atk = np.full_like(df_i, en["pwr"] + en["agi"] // SKILL_AGI_HALF_DIV)
            p_def_eff = df_i + agi_i // BREATH_DEF_WEIGHT
            e_phys_opp = np.minimum(
                ENEMY_PHYS_OPPOSED_MAX, eval_opposed_factor_vec(e_atk, p_def_eff, mod_pct, cid)
            )
            e_phys = scale_pct_round_pos(e_phys_base, e_phys_opp, DAMAGE_CAP_UNCAPPED).astype(
                np.float64
            )
            e_phys = np.maximum(1.0, e_phys * fm_dtk[None, :, None] * def_syn[None, :, :])

            e_sp_base = scale_enemy_ability(
                en["spell"], en, base_lvl, cid, preset.world_tier, preset.boss_mode, False
            )
            e_sp_opp = np.minimum(
                ENEMY_MAGIC_OPPOSED_MAX,
                eval_opposed_factor_vec(np.full_like(int_i, en["int"]), int_i, mod_pct, cid),
            )
            e_spell = scale_pct_round_pos(
                np.full_like(int_i, e_sp_base), e_sp_opp, DAMAGE_CAP_UNCAPPED
            ).astype(np.float64)
            e_inc = np.maximum(e_phys, e_spell)
            # Target-weighted TTD [210, 6, 3]
            member_ttd = hp / np.maximum(1.0, e_inc * fm_weights[None, :, :])
            aggro_ttd = np.mean(member_ttd, axis=2)
            squishy_ttd = np.min(hp / np.maximum(1.0, e_inc), axis=2)

            # Healing% [210, 6, 3]
            _, dt_heal, _, _ = eval_dt_coupling(preset.world_tier, cid)
            h_b = eval_bounded_stat_bonus_vec(
                int_i, HEAL_INT_SOFT_CAP, prof.heal_cap, HEAL_INT_HALF_K, mod_pct, True, cid
            )
            heal_amt = scale_pct_round_pos(
                np.full_like(int_i, 150), h_b, DAMAGE_CAP_UNCAPPED
            ).astype(np.float64)
            heal_amt = heal_amt * dt_heal * heal_syn[None, :, :]
            heal_pct = 100.0 * heal_amt / np.maximum(1.0, hp)
            mean_heal_pct = np.mean(heal_pct, axis=2)

            # Hit / Evade / Status bands [210, 6]
            p_hit = np.mean(
                eval_phys_hit_vec(
                    acc,
                    agi_i,
                    np.full_like(agi_i, en["agi"]),
                    np.full_like(agi_i, en["eva"]),
                    np.full_like(agi_i, base_lvl),
                    np.full_like(agi_i, en["level"]),
                    True,
                    preset.rng_mode,
                    cid,
                ),
                axis=2,
            )
            p_eva = np.mean(
                eval_phys_evade_vec(
                    eva,
                    np.full_like(agi_i, en["agi"]),
                    agi_i,
                    np.full_like(agi_i, en["acc"]),
                    True,
                    preset.rng_mode,
                    cid,
                    False,
                ),
                axis=2,
            )
            status_hit = np.mean(
                eval_status_hit_vec(
                    70, int_i, np.full_like(int_i, en["int"]), 100, True, preset.rng_mode, cid
                ),
                axis=2,
            )

            # Spell/Phys ratio [210, 6]
            sp_ratio = np.mean(p_mag_eff, axis=2) / np.maximum(1.0, np.mean(p_phys, axis=2))

            # AP sustainability (proxy: turns of T3 cast before AP empty) [210, 6]
            ap_cost_t3 = max(1.0, 12.0 * (preset.ap_cost_pct / 100.0) * prof.ap_cost_mult)
            ap_turns = np.mean(p7["max_ap"][perms][:, None, :] / ap_cost_t3, axis=2)

            # Composite Pareto Sweet-Spot Score [0..100] [210, 6]
            htk_score = np.clip(100.0 - 5.2 * np.abs(p_htk - 10.5), 0.0, 100.0)
            ttd_score = np.clip(100.0 - 20.0 * np.abs(squishy_ttd - 3.0), 0.0, 100.0)
            parity_score = np.clip(100.0 - 80.0 * np.abs(sp_ratio - 1.05), 0.0, 100.0)
            heal_score = np.clip(
                100.0
                - 1.2 * np.maximum(0.0, 50.0 - mean_heal_pct)
                - 0.5 * np.maximum(0.0, mean_heal_pct - 95.0),
                0.0,
                100.0,
            )
            hit_score = np.where((p_hit >= 65.0) & (p_hit <= 100.0), 100.0, 65.0)
            ap_score = np.clip(100.0 * np.minimum(1.0, ap_turns / 8.0), 0.0, 100.0)
            sweet_score = (
                0.28 * htk_score
                + 0.24 * ttd_score
                + 0.20 * parity_score
                + 0.14 * heal_score
                + 0.08 * hit_score
                + 0.06 * ap_score
            )

            svd_rows.append(
                [
                    float(np.mean(p_htk)),
                    float(np.mean(squishy_ttd)),
                    float(np.mean(aggro_ttd)),
                    float(np.mean(sp_ratio)),
                    float(np.mean(mean_heal_pct)),
                    float(np.mean(p_hit)),
                    float(np.mean(p_eva)),
                    float(np.mean(status_hit)),
                    float(np.mean(ap_turns)),
                    float(weak_pct),
                    float(res_pct),
                    float(pack_diff_pct),
                    float(gk["hp"]),
                ]
            )

            for fi, fm in enumerate(FORMATIONS):
                for pi in range(len(perms)):
                    records.append(
                        {
                            "preset": preset.name,
                            "curve": CURVE_NAMES[cid],
                            "formation": fm.name,
                            "slot_perm": perm_names[pi],
                            "trio": combo_names[pi],
                            "world_tier": preset.world_tier,
                            "pack_count": pack_count,
                            "pack_diff_pct": pack_diff_pct,
                            "p_htk": float(p_htk[pi, fi]),
                            "squishy_ttd": float(squishy_ttd[pi, fi]),
                            "aggro_ttd": float(aggro_ttd[pi, fi]),
                            "spell_phys_ratio": float(sp_ratio[pi, fi]),
                            "heal_pct": float(mean_heal_pct[pi, fi]),
                            "p_hit": float(p_hit[pi, fi]),
                            "p_eva": float(p_eva[pi, fi]),
                            "status_hit": float(status_hit[pi, fi]),
                            "ap_turns": float(ap_turns[pi, 0]),
                            "weak_mult": weak_pct,
                            "resist_pen": res_pct,
                            "sweet_spot": float(sweet_score[pi, fi]),
                        }
                    )

    full_df = pl.DataFrame(records)

    # Compact Polars summary: aggregate by (preset, curve, formation) and keep top/bottom slot insights separately.
    summary_df = (
        full_df.group_by(
            ["preset", "curve", "formation", "world_tier", "pack_count", "pack_diff_pct"]
        )
        .agg(
            [
                pl.col("sweet_spot").mean().round(2).alias("mean_sweet_spot"),
                pl.col("sweet_spot").max().round(2).alias("max_sweet_spot"),
                pl.col("sweet_spot").min().round(2).alias("min_sweet_spot"),
                pl.col("p_htk").mean().round(2).alias("mean_htk"),
                pl.col("squishy_ttd").min().round(2).alias("min_squishy_ttd"),
                pl.col("aggro_ttd").mean().round(2).alias("mean_aggro_ttd"),
                pl.col("spell_phys_ratio").mean().round(3).alias("spell_phys_ratio"),
                pl.col("heal_pct").mean().round(2).alias("mean_heal_pct"),
                pl.col("p_hit").mean().round(2).alias("mean_hit_pct"),
                pl.col("p_eva").mean().round(2).alias("mean_eva_pct"),
                pl.col("status_hit").mean().round(2).alias("mean_status_pct"),
                pl.col("ap_turns").mean().round(2).alias("mean_ap_turns"),
                pl.col("weak_mult").first().round(3).alias("weak_mult"),
                pl.col("resist_pen").first().round(3).alias("resist_pen"),
            ]
        )
        .sort(["preset", "mean_sweet_spot"], descending=[False, True])
    )

    # SVD conditioning on standardized axis matrix (no duplicated/collinear columns).
    x = np.array(svd_rows, dtype=np.float64)
    std = np.std(x, axis=0)
    keep = std > 1e-9
    xz = (x[:, keep] - np.mean(x[:, keep], axis=0)) / std[keep]
    s_vals = np.linalg.svd(xz, compute_uv=False)
    pc1_var = float((s_vals[0] ** 2) / np.sum(s_vals**2)) * 100.0
    cond_num = float(s_vals[0] / s_vals[-1])
    rho, _ = stats.spearmanr(full_df["p_htk"].to_numpy(), full_df["sweet_spot"].to_numpy())

    metrics = {
        "total_eval_rows": float(len(full_df)),
        "svd_cond": cond_num,
        "pc1_var_pct": pc1_var,
        "htk_score_spearman": float(rho),
    }
    return full_df, summary_df, metrics


# ---------------------------------------------------------------------------
# 3. DragonTrialDirector multi-battle convergence trajectories
# ---------------------------------------------------------------------------


@dataclass
class DirectorState:
    phase: DirectorPhase
    baseline_tier: int
    active_tier: int
    stomp_streak: int = 0
    struggle_streak: int = 0
    cooldown_battles: int = 0


def step_dragon_trial_director(
    state: DirectorState,
    mode: int,
    *,
    turns: int,
    avg_hp_pct: int,
    ko_count: int,
    party_wiped: bool,
    escaped_struggle: bool,
    is_scripted: bool,
) -> None:
    if mode == DIRECTOR_OFF or is_scripted:
        state.phase = DirectorPhase.DISABLED if mode == DIRECTOR_OFF else state.phase
        if mode == DIRECTOR_OFF:
            state.active_tier = state.baseline_tier
            state.stomp_streak = 0
            state.struggle_streak = 0
            state.cooldown_battles = 0
        return

    if state.cooldown_battles > 0:
        state.cooldown_battles -= 1
        state.phase = DirectorPhase.COOLDOWN if state.cooldown_battles > 0 else DirectorPhase.STEADY
        return

    stomp_req = {DIRECTOR_GENTLE: 4, DIRECTOR_STANDARD: 3, DIRECTOR_AGGRESSIVE: 2}[mode]
    clean_stomp = turns <= 3 and avg_hp_pct >= 75 and ko_count == 0 and not party_wiped
    grueling = ko_count >= 2 or avg_hp_pct < 25 or turns >= 10

    if party_wiped or escaped_struggle:
        state.active_tier = max(WORLD_TIER_MIN, state.active_tier - 1)
        state.stomp_streak = 0
        state.struggle_streak = 0
        state.phase = DirectorPhase.RELIEF
        state.cooldown_battles = 2
        return

    if clean_stomp:
        state.stomp_streak += 1
        state.struggle_streak = 0
        if state.stomp_streak >= stomp_req:
            state.active_tier = min(WORLD_TIER_MAX, state.active_tier + 1)
            state.stomp_streak = 0
            state.phase = DirectorPhase.ESCALATING
            state.cooldown_battles = 2
        else:
            state.phase = DirectorPhase.CALIBRATING
        return

    if grueling:
        state.struggle_streak += 1
        state.stomp_streak = 0
        if state.struggle_streak >= 2:
            state.active_tier = max(WORLD_TIER_MIN, state.active_tier - 1)
            state.struggle_streak = 0
            state.phase = DirectorPhase.RELIEF
            state.cooldown_battles = 2
        else:
            state.phase = DirectorPhase.CALIBRATING
        return

    state.stomp_streak = 0
    state.struggle_streak = 0
    state.phase = DirectorPhase.STEADY


def simulate_director_trajectories(battles: int = 40) -> pl.DataFrame:
    squads = (
        ("Underleveled", -4),
        ("Balanced", 0),
        ("Overleveled", 5),
    )
    rows: list[dict[str, object]] = []
    for mode in (DIRECTOR_GENTLE, DIRECTOR_STANDARD, DIRECTOR_AGGRESSIVE):
        for sq_name, sq_power_offset in squads:
            for baseline in (0, 4):
                st = DirectorState(DirectorPhase.CALIBRATING, baseline, baseline)
                for b in range(1, battles + 1):
                    # Synthetic battle outcome reacts to delta = squad_power_offset - active_tier.
                    # Scripted event at battle 15 must be ignored by director.
                    is_scripted = b == 15
                    gap = sq_power_offset - (st.active_tier - baseline)
                    if is_scripted:
                        turns, avg_hp, kos, wiped, esc = 2, 95, 0, False, False
                    elif gap >= 2:
                        turns, avg_hp, kos, wiped, esc = 2, 90, 0, False, False
                    elif gap <= -4:
                        turns, avg_hp, kos, wiped, esc = 9, 0, 3, True, False
                    elif gap <= -2:
                        turns, avg_hp, kos, wiped, esc = 11, 22, 2, False, False
                    else:
                        turns, avg_hp, kos, wiped, esc = 5, 62, 0, False, False

                    step_dragon_trial_director(
                        st,
                        mode,
                        turns=turns,
                        avg_hp_pct=avg_hp,
                        ko_count=kos,
                        party_wiped=wiped,
                        escaped_struggle=esc,
                        is_scripted=is_scripted,
                    )
                    rows.append(
                        {
                            "director_mode": DIRECTOR_MODE_NAMES[mode],
                            "squad": sq_name,
                            "baseline_tier": baseline,
                            "battle": b,
                            "active_tier": st.active_tier,
                            "phase": PHASE_NAMES[int(st.phase)],
                            "is_scripted": int(is_scripted),
                            "turns": turns,
                            "avg_hp_pct": avg_hp,
                            "ko_count": kos,
                        }
                    )
    return pl.DataFrame(rows)


# ---------------------------------------------------------------------------
# 4. Vector SVG generator (zero Pillow / zero external raster dependencies)
# ---------------------------------------------------------------------------


def write_svg_dashboard(out_path: Path, full_df: pl.DataFrame, traj_df: pl.DataFrame) -> None:
    width, height = 1120, 620
    preset_stats = (
        full_df.filter(
            pl.col("curve")
            == pl.col("preset").replace_strict(
                {p.name: CURVE_NAMES[p.curve] for p in SCALING_PRESETS}
            )
        )
        .group_by("preset")
        .agg(
            [
                pl.col("sweet_spot").mean().alias("sweet"),
                pl.col("p_htk").mean().alias("htk"),
                pl.col("squishy_ttd").mean().alias("ttd"),
            ]
        )
    )
    pmap = {r["preset"]: r for r in preset_stats.iter_rows(named=True)}
    preset_order = [p.name for p in SCALING_PRESETS]
    colors = ["#7c8ba1", "#38bdf8", "#34d399", "#fbbf24", "#f87171", "#c084fc"]

    parts: list[str] = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">',
        '<rect width="100%" height="100%" fill="#0f172a"/>',
        '<text x="32" y="38" fill="#f8fafc" font-family="ui-sans-serif,system-ui,sans-serif" font-size="20" font-weight="700">BOF3 Enhanced: 6 Scaling Presets and DragonTrialDirector Convergence</text>',
        '<text x="32" y="58" fill="#94a3b8" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">Vectorized sweep over 210 slot permutations P(7,3) x 6 formations x 9 curves x 6 presets (Myria Lv 50 baseline)</text>',
    ]

    # Panel 1: 6 Preset Sweet-Spot bar chart (left)
    p1x, p1y, p1w, p1h = 40, 92, 480, 250
    parts.append(
        f'<rect x="{p1x}" y="{p1y}" width="{p1w}" height="{p1h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p1x + 16}" y="{p1y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">Preset Sweet-Spot Score (0 to 100)</text>'
    )
    bar_w = 56
    gap = 18
    base_y = p1y + p1h - 46
    chart_h = p1h - 90
    for idx, name in enumerate(preset_order):
        val = float(pmap[name]["sweet"])
        bh = (val / 100.0) * chart_h
        bx = p1x + 28 + idx * (bar_w + gap)
        by = base_y - bh
        parts.append(
            f'<rect x="{bx}" y="{by:.1f}" width="{bar_w}" height="{bh:.1f}" rx="4" fill="{colors[idx]}"/>'
        )
        parts.append(
            f'<text x="{bx + bar_w / 2:.1f}" y="{by - 6:.1f}" text-anchor="middle" fill="#f8fafc" font-family="ui-monospace,monospace" font-size="11">{val:.1f}</text>'
        )
        parts.append(
            f'<text x="{bx + bar_w / 2:.1f}" y="{base_y + 16}" text-anchor="middle" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="10">{name}</text>'
        )
        htk_v = float(pmap[name]["htk"])
        parts.append(
            f'<text x="{bx + bar_w / 2:.1f}" y="{base_y + 30}" text-anchor="middle" fill="#64748b" font-family="ui-monospace,monospace" font-size="9">{htk_v:.1f} HTK</text>'
        )

    # Panel 2: Director Convergence Trajectories (right, baseline=0)
    p2x, p2y, p2w, p2h = 548, 92, 532, 250
    parts.append(
        f'<rect x="{p2x}" y="{p2y}" width="{p2w}" height="{p2h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p2x + 16}" y="{p2y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">DragonTrialDirector Convergence (Baseline DT=0, 40 Battles)</text>'
    )
    gx, gy, gw, gh = p2x + 48, p2y + 46, p2w - 72, p2h - 86
    min_t, max_t = -5.0, 8.0
    for tick in (-4, -2, 0, 2, 4, 6, 8):
        ty = gy + gh - ((tick - min_t) / (max_t - min_t)) * gh
        parts.append(
            f'<line x1="{gx}" y1="{ty:.1f}" x2="{gx + gw}" y2="{ty:.1f}" stroke="#334155" stroke-dasharray="3,3"/>'
        )
        parts.append(
            f'<text x="{gx - 8}" y="{ty + 4:.1f}" text-anchor="end" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="10">{tick:+d}</text>'
        )

    line_specs = (
        ("Gentle", "Overleveled", "#38bdf8", ""),
        ("Standard", "Overleveled", "#34d399", ""),
        ("Aggressive", "Overleveled", "#f87171", ""),
        ("Standard", "Underleveled", "#fbbf24", "5,3"),
        ("Aggressive", "Underleveled", "#c084fc", "5,3"),
        ("Standard", "Balanced", "#94a3b8", "2,2"),
    )
    for dmode, sq, col, dash in line_specs:
        sub = traj_df.filter(
            (pl.col("director_mode") == dmode)
            & (pl.col("squad") == sq)
            & (pl.col("baseline_tier") == 0)
        ).sort("battle")
        pts = []
        for r in sub.iter_rows(named=True):
            px = gx + ((r["battle"] - 1) / 39.0) * gw
            py = gy + gh - ((float(r["active_tier"]) - min_t) / (max_t - min_t)) * gh
            pts.append(f"{px:.1f},{py:.1f}")
        d_attr = f' stroke-dasharray="{dash}"' if dash else ""
        parts.append(
            f'<polyline fill="none" stroke="{col}" stroke-width="2.2"{d_attr} points="{" ".join(pts)}"/>'
        )

    # Legend inside Panel 2
    lx, ly = gx + 6, gy + gh + 22
    for i, (dmode, sq, col, _) in enumerate(line_specs):
        ox = lx + (i % 3) * 160
        oy = ly + (i // 3) * 14
        parts.append(
            f'<line x1="{ox}" y1="{oy - 4}" x2="{ox + 14}" y2="{oy - 4}" stroke="{col}" stroke-width="2.5"/>'
        )
        parts.append(
            f'<text x="{ox + 18}" y="{oy}" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="9.5">{dmode}/{sq}</text>'
        )

    # Panel 3: 9 Curves x 6 Formations heatmap (bottom full width)
    p3x, p3y, p3w, p3h = 40, 366, 1040, 224
    parts.append(
        f'<rect x="{p3x}" y="{p3y}" width="{p3w}" height="{p3h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p3x + 16}" y="{p3y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">9 Scaling Curves x 6 Formations Mean Sweet-Spot (Modern Preset Stats)</text>'
    )
    heat = (
        full_df.filter(pl.col("preset") == "Modern")
        .group_by(["curve", "formation"])
        .agg(pl.col("sweet_spot").mean().alias("sweet"))
    )
    hmap = {(r["curve"], r["formation"]): float(r["sweet"]) for r in heat.iter_rows(named=True)}
    cw, ch = 100, 23
    ox0, oy0 = p3x + 108, p3y + 52
    for ci, cname in enumerate(CURVE_NAMES):
        parts.append(
            f'<text x="{ox0 + ci * cw + cw / 2:.1f}" y="{oy0 - 8}" text-anchor="middle" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="10">{cname}</text>'
        )
    for fi, fm in enumerate(FORMATIONS):
        ry = oy0 + fi * (ch + 3)
        parts.append(
            f'<text x="{ox0 - 10}" y="{ry + 16}" text-anchor="end" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="11">{fm.name}</text>'
        )
        for ci, cname in enumerate(CURVE_NAMES):
            val = hmap[(cname, fm.name)]
            t = max(0.0, min(1.0, (val - 55.0) / 35.0))
            r_c = int(220 * (1.0 - t) + 34 * t)
            g_c = int(80 * (1.0 - t) + 197 * t)
            b_c = int(95 * (1.0 - t) + 160 * t)
            rx = ox0 + ci * cw + 2
            parts.append(
                f'<rect x="{rx}" y="{ry}" width="{cw - 4}" height="{ch}" rx="3" fill="rgb({r_c},{g_c},{b_c})"/>'
            )
            parts.append(
                f'<text x="{rx + (cw - 4) / 2:.1f}" y="{ry + 16}" text-anchor="middle" fill="#0f172a" font-family="ui-monospace,monospace" font-size="10" font-weight="700">{val:.1f}</text>'
            )

    parts.append("</svg>")
    svg_text = "\n".join(parts) + "\n"
    ET.fromstring(svg_text)  # Guarantee strict XML validity.
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(svg_text, encoding="utf-8")


# ---------------------------------------------------------------------------
# 5. Human-readable Markdown report (zero prose dashes, zero filler)
# ---------------------------------------------------------------------------


def write_markdown_report(
    out_path: Path,
    full_df: pl.DataFrame,
    traj_df: pl.DataFrame,
    parity_rows: int,
    int_drift: int,
    float_drift: float,
    elapsed_s: float,
    metrics: dict[str, float],
) -> None:
    preset_curve_map = {p.name: CURVE_NAMES[p.curve] for p in SCALING_PRESETS}
    preset_tbl = (
        full_df.filter(pl.col("curve") == pl.col("preset").replace_strict(preset_curve_map))
        .group_by(["preset", "curve", "world_tier", "pack_count"])
        .agg(
            [
                pl.col("sweet_spot").mean().alias("sweet"),
                pl.col("p_htk").mean().alias("htk"),
                pl.col("squishy_ttd").mean().alias("sq_ttd"),
                pl.col("aggro_ttd").mean().alias("ag_ttd"),
                pl.col("spell_phys_ratio").mean().alias("sp_ratio"),
                pl.col("heal_pct").mean().alias("heal_pct"),
                pl.col("p_hit").mean().alias("hit"),
                pl.col("p_eva").mean().alias("eva"),
            ]
        )
    )
    pmap = {r["preset"]: r for r in preset_tbl.iter_rows(named=True)}

    curve_tbl = (
        full_df.filter(pl.col("preset") == "Modern")
        .group_by("curve")
        .agg(
            [
                pl.col("sweet_spot").mean().alias("sweet"),
                pl.col("p_htk").mean().alias("htk"),
                pl.col("squishy_ttd").mean().alias("sq_ttd"),
                pl.col("spell_phys_ratio").mean().alias("sp_ratio"),
                pl.col("heal_pct").mean().alias("heal_pct"),
                pl.col("ap_turns").mean().alias("ap_turns"),
                pl.col("weak_mult").first().alias("weak_mult"),
                pl.col("resist_pen").first().alias("res_pen"),
            ]
        )
        .sort("sweet", descending=True)
    )

    fm_tbl = (
        full_df.filter((pl.col("preset") == "Modern") & (pl.col("curve") == "Balanced"))
        .group_by("formation")
        .agg(
            [
                pl.col("sweet_spot").mean().alias("sweet"),
                pl.col("p_htk").mean().alias("htk"),
                pl.col("aggro_ttd").mean().alias("ag_ttd"),
                pl.col("heal_pct").mean().alias("heal_pct"),
            ]
        )
        .sort("sweet", descending=True)
    )

    perm_tbl = (
        full_df.filter((pl.col("preset") == "Modern") & (pl.col("curve") == "Balanced"))
        .group_by("slot_perm")
        .agg(
            [
                pl.col("sweet_spot").mean().alias("sweet"),
                pl.col("p_htk").mean().alias("htk"),
                pl.col("squishy_ttd").mean().alias("sq_ttd"),
                pl.col("spell_phys_ratio").mean().alias("sp_ratio"),
            ]
        )
        .sort("sweet", descending=True)
    )

    dir_end = traj_df.filter((pl.col("battle") == 40) & (pl.col("baseline_tier") == 0)).sort(
        ["director_mode", "squad"]
    )

    lines = [
        "# Python Vectorized Scaling Preset and Director Sweet Spots",
        "",
        "Generated by `uv run tools/sim_scaling_py.py` using NumPy, SciPy, and Polars.",
        "",
        "## Verification Summary",
        "",
        "| Metric | Value |",
        "| :--- | ---: |",
        f"| Runtime | {elapsed_s:.2f} s |",
        f"| CSV parity rows checked (`scaling_matrix.csv`) | {parity_rows} |",
        f"| Max integer drift vs C++ | {int_drift} |",
        f"| Max rounded 2dp float drift vs C++ | {float_drift:.6f} |",
        f"| Full permutation evaluations | {int(metrics['total_eval_rows']):,} |",
        f"| SVD condition number | {metrics['svd_cond']:.2f} |",
        f"| PC1 explained variance | {metrics['pc1_var_pct']:.1f}% |",
        f"| Spearman rho (HTK vs Sweet-Spot) | {metrics['htk_score_spearman']:.3f} |",
        "",
        "## Six Curated Scaling Presets (Dragon Trial Axis)",
        "",
        "| Preset | Curve | DT | Pack | Sweet-Spot | Mean HTK | Squishy TTD | Aggro TTD | Spell/Phys | Heal% | Hit% | Evade% |",
        "| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for p in SCALING_PRESETS:
        r = pmap[p.name]
        lines.append(
            f"| {p.name} | {r['curve']} | {r['world_tier']:+d} | {r['pack_count']} | "
            f"{r['sweet']:.2f} | {r['htk']:.2f} | {r['sq_ttd']:.2f} | {r['ag_ttd']:.2f} | "
            f"{r['sp_ratio']:.2f}x | {r['heal_pct']:.1f}% | {r['hit']:.1f}% | {r['eva']:.1f}% |"
        )

    lines += [
        "",
        "## Nine Scaling Curves (Modern Stats, 210 Permutations x 6 Formations)",
        "",
        "| Curve | Sweet-Spot | Mean HTK | Squishy TTD | Spell/Phys | Heal% | AP Turns | Weak Mult | Resist Pen |",
        "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for r in curve_tbl.iter_rows(named=True):
        lines.append(
            f"| {r['curve']} | {r['sweet']:.2f} | {r['htk']:.2f} | {r['sq_ttd']:.2f} | "
            f"{r['sp_ratio']:.2f}x | {r['heal_pct']:.1f}% | {r['ap_turns']:.1f} | "
            f"{r['weak_mult']:.2f}x | {r['res_pen']:.2f}x |"
        )

    lines += [
        "",
        "## Six Retail Formations (Modern / Balanced)",
        "",
        "| Formation | Sweet-Spot | Mean HTK | Aggro TTD | Heal% |",
        "| :--- | ---: | ---: | ---: | ---: |",
    ]
    for r in fm_tbl.iter_rows(named=True):
        lines.append(
            f"| {r['formation']} | {r['sweet']:.2f} | {r['htk']:.2f} | {r['ag_ttd']:.2f} | {r['heal_pct']:.1f}% |"
        )

    lines += [
        "",
        "## Top 5 and Bottom 5 Ordered Party Slot Permutations P(7,3)",
        "",
        "| Rank | Slot Order (Front / Mid / Back) | Sweet-Spot | Mean HTK | Squishy TTD | Spell/Phys |",
        "| :--- | :--- | ---: | ---: | ---: | ---: |",
    ]
    total_perms = len(perm_tbl)
    for idx in list(range(5)) + list(range(total_perms - 5, total_perms)):
        r = perm_tbl.row(idx, named=True)
        lines.append(
            f"| {idx + 1} | {r['slot_perm']} | {r['sweet']:.2f} | {r['htk']:.2f} | "
            f"{r['sq_ttd']:.2f} | {r['sp_ratio']:.2f}x |"
        )

    lines += [
        "",
        "## DragonTrialDirector Convergence (40 Battles, Baseline DT=0)",
        "",
        "| Mode | Squad | Final Tier | Final Phase |",
        "| :--- | :--- | ---: | :--- |",
    ]
    for r in dir_end.iter_rows(named=True):
        lines.append(
            f"| {r['director_mode']} | {r['squad']} | {r['active_tier']:+d} | {r['phase']} |"
        )

    lines += [
        "",
        "![Presets and Director Convergence](../assets/sim_presets_and_director.svg)",
        "",
    ]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


# ---------------------------------------------------------------------------
# 6. Exhaustive Mechanics Matrix (#405): regen, dragons, cadence, rates,
#    17 masters, recovery, economy, and adventure/minigames
# ---------------------------------------------------------------------------

FIXED_POINT_SCALE = 10000
TURN_REGEN_BASE_BP = 200
TURN_REGEN_AP_BASE_BP = 225
TURN_REGEN_STAT_SOFT_CAP = 200
TURN_REGEN_STAT_DIVISOR = 2
PECO_REGEN_PCT = 110
PECO_DRAIN_PCT = 90
FIELD_REGEN_BASE_HP_RATE = 25
FIELD_REGEN_BASE_HP_FLAT = 800
FIELD_REGEN_BASE_AP_RATE = 20
FIELD_REGEN_BASE_AP_FLAT = 550
STEAL_CEILING = 256
DROP_CEILING = 255
ESCAPE_CEILING = 64

ALL_8_DRAGONS = (
    ("Whelp", 4, 2),
    ("Kaiser", 16, 10),
    ("Warrior", 8, 5),
    ("Myrmidon", 10, 6),
    ("Tiamat", 14, 9),
    ("Behemoth", 10, 7),
    ("Pygmy", 6, 3),
    ("Mammoth", 12, 8),
)

# All 17 retail Masters: (name, hp, ap, pwr, def, agi, intel, base_lesson_lvls)
ALL_17_MASTERS = (
    ("Bunyan", 2, -3, 2, 1, 0, 0, 4),
    ("Mygas", -1, 1, -1, -1, 0, 2, 4),
    ("Yggdrasil", -1, 1, -1, 0, 0, 1, 5),
    ("D'lonzo", 0, 0, 1, 0, 1, 0, 4),
    ("Fahl", 4, -3, 1, 3, -1, -3, 4),
    ("Durandal", 0, 0, 0, 0, 0, 0, 3),
    ("Giotto", 4, 3, -1, -1, -1, 0, 5),
    ("Hondara", 0, 1, -1, 0, 0, 1, 4),
    ("Emitai", -2, 4, -2, -2, 0, 4, 5),
    ("Deis", -3, 3, 1, -1, 1, 3, 6),
    ("Hachio", 2, -2, 2, 1, -1, -1, 4),
    ("Ladon", -6, -6, 2, 2, 2, 2, 5),
    ("Meryleep", -1, 0, -1, -1, 2, 0, 4),
    ("Wynn", 0, 0, 0, 0, 0, 0, 3),
    ("Lee", 0, 0, 0, 0, 0, 0, 3),
    ("Bais", 0, 0, 0, 0, 0, 0, 3),
    ("Lang", 0, 0, 0, 0, 0, 0, 3),
)


def step_fixed_point_pool(
    acc: int,
    step_fp: int,
    scale: int,
    current: int,
    max_val: int,
    healing: bool,
    drain_floor: int,
) -> tuple[int, int]:
    if (
        scale == 0
        or max_val == 0
        or (healing and current >= max_val)
        or ((not healing) and current <= drain_floor)
    ):
        return 0, 0
    delta = (acc // scale) + (step_fp // scale)
    rem = (acc % scale) + (step_fp % scale)
    if rem >= scale:
        delta += 1
        rem -= scale
    room = (max_val - current) if healing else (current - drain_floor)
    return min(delta, room), rem


def compute_combat_regen_rate_bp(
    raw_stat: int,
    *,
    is_hp: bool,
    healing: bool,
    setting_pct: int,
    curve_id: int,
    world_tier: int,
    formation_id: int,
    slot: int,
    is_peco: bool,
) -> int:
    eff = eval_effective_stat(raw_stat, TURN_REGEN_STAT_SOFT_CAP, curve_id)
    rate_bp = (TURN_REGEN_BASE_BP if is_hp else TURN_REGEN_AP_BASE_BP) + (
        eff // TURN_REGEN_STAT_DIVISOR
    )
    edge = party_edge_pct(setting_pct)
    rate_bp = int(apply_party_factor(rate_bp, PERCENT + edge if healing else PERCENT - edge))
    if healing:
        rmult = CURVE_PROFILES[curve_id].regen_mult * eval_dt_coupling(world_tier, curve_id)[3]
        if rmult != 1.0:
            rate_bp = max(0, llround_scalar(float(rate_bp) * rmult))
        syn = eval_formation_bonus_pct(formation_id, slot, True, BonusKind.REGEN, curve_id)
        rate_bp = int(apply_party_factor(rate_bp, syn))
    if is_hp and is_peco:
        rate_bp = int(apply_party_factor(rate_bp, PECO_REGEN_PCT if healing else PECO_DRAIN_PCT))
    return rate_bp


def select_harmonic_speed_index(
    base_idx: int, speed_pct: int, accum: int, min_idx: int = 1, max_idx: int = 5
) -> tuple[int, int]:
    if speed_pct == PERCENT:
        return base_idx, accum

    def idx_pct_x2(idx: int) -> int:
        shift = idx - base_idx
        base_x2 = PERCENT * 2
        return (base_x2 << shift) if shift >= 0 else (base_x2 >> (-shift))

    s = speed_pct * 2
    min_x2 = idx_pct_x2(min_idx)
    max_x2 = idx_pct_x2(max_idx)
    if s <= min_x2:
        return min_idx, accum
    if s >= max_x2:
        return max_idx, accum
    lo_idx = min_idx
    lo_x2 = min_x2
    while lo_idx + 1 < max_idx and lo_x2 * 2 <= s:
        lo_idx += 1
        lo_x2 *= 2
    hi_idx = lo_idx + 1
    if s == lo_x2:
        return lo_idx, accum
    next_acc = accum + 2 * (s - lo_x2)
    if next_acc >= s:
        return hi_idx, next_acc - s
    return lo_idx, next_acc


def apply_learn_rate_percent(denom: int, pct: int) -> int:
    if pct <= 0 or denom <= 0:
        return 0
    if pct == PERCENT:
        return max(1, min(255, denom))
    half = pct // 2
    return max(1, min(255, (denom * PERCENT + half) // pct))


def eval_learn_denom_fair(denom: int, attempts: int) -> int:
    if denom <= 1:
        return denom
    if attempts >= 4:
        return 1
    start = min(denom, max(1, ((denom * 2) + 2) // 3))
    return max(1, start >> max(0, min(7, attempts)))


def eval_learn_denom_smooth(denom: int, attempts: int) -> int:
    if denom <= 1:
        return denom
    if attempts >= 3:
        return 1
    start = min(max(1, (denom + 1) // 2), 8)
    return max(1, start >> max(0, min(3, attempts)))


def eval_learn_denom_fast(denom: int, attempts: int) -> int:
    if denom <= 1:
        return denom
    if attempts >= 2:
        return 1
    start = min(max(1, (denom + 3) // 4), 4)
    return max(1, start >> max(0, min(2, attempts)))


def scale_post_table_exp(
    row_index: int, vanilla_rows: int, base: int, step: int, ceiling: int, curve_id: int
) -> int:
    k = max(0, row_index - (vanilla_rows - 1))
    if curve_id == CurveId.CLASSIC:
        return min(ceiling, base + step * k)
    exp = CURVE_PROFILES[curve_id].post_table_exp
    return min(ceiling, max(0, llround_scalar(float(base) + float(step) * (float(k) ** exp))))


def _sim_dragon_and_regen(
    rows: list[dict[str, object]],
) -> tuple[int, list[tuple[str, int, float]]]:
    underflows = 0
    max_ap = 160
    dragon_summary: list[tuple[str, int, float]] = []
    for dname, init_cost, turn_cost in ALL_8_DRAGONS:
        turns_acc = []
        for ap_pct in (50, 75, 100, 125, 150):
            for cid in range(len(CURVE_NAMES)):
                prof = CURVE_PROFILES[cid]
                eff_init = max(
                    1, min(255, llround_scalar(init_cost * (ap_pct / 100.0) * prof.dragon_ap_mult))
                )
                eff_turn = max(
                    1, min(255, llround_scalar(turn_cost * (ap_pct / 100.0) * prof.dragon_ap_mult))
                )
                for regen_pct in (0, 50, 100):
                    ap = max_ap - eff_init
                    acc = 0
                    rate_bp = compute_combat_regen_rate_bp(
                        140,
                        is_hp=False,
                        healing=True,
                        setting_pct=regen_pct,
                        curve_id=cid,
                        world_tier=0,
                        formation_id=0,
                        slot=0,
                        is_peco=False,
                    )
                    step_fp = max_ap * rate_bp * abs(regen_pct) // PERCENT if regen_pct > 0 else 0
                    turns = 0
                    while ap >= 0 and turns < 99:
                        if regen_pct > 0:
                            gain, acc = step_fixed_point_pool(
                                acc, step_fp, FIXED_POINT_SCALE, ap, max_ap, True, 0
                            )
                            ap = min(max_ap, ap + gain)
                        if ap < eff_turn:
                            break
                        ap -= eff_turn
                        turns += 1
                    turns_acc.append(turns)
                    rows.append(
                        {
                            "domain": "dragon_sustain",
                            "label": dname,
                            "curve": CURVE_NAMES[cid],
                            "mode": f"ap_{ap_pct}_regen_{regen_pct}",
                            "param_a": float(eff_init),
                            "param_b": float(eff_turn),
                            "value": float(turns),
                            "metric": "sustain_turns",
                        }
                    )
        dragon_summary.append((dname, init_cost, float(np.mean(turns_acc))))

    for is_peco in (False, True):
        for fm_id, slot, fname in ((0, 0, "Normal"), (5, 2, "Refuge_S2")):
            for cid in range(len(CURVE_NAMES)):
                bp = compute_combat_regen_rate_bp(
                    120,
                    is_hp=True,
                    healing=True,
                    setting_pct=100,
                    curve_id=cid,
                    world_tier=4,
                    formation_id=fm_id,
                    slot=slot,
                    is_peco=is_peco,
                )
                rows.append(
                    {
                        "domain": "combat_regen",
                        "label": f"{fname}_{'Peco' if is_peco else 'Std'}",
                        "curve": CURVE_NAMES[cid],
                        "mode": "dt_+4",
                        "param_a": float(fm_id),
                        "param_b": float(slot),
                        "value": float(bp),
                        "metric": "rate_bp",
                    }
                )
    return underflows, dragon_summary


def _sim_field_and_cadence(rows: list[dict[str, object]]) -> float:
    for max_hp in (100, 500, 999, 2000, 5000, 9999):
        for cid in range(len(CURVE_NAMES)):
            for wt in (-5, 0, 4, 8, 12, 16):
                if max_hp <= RETAIL_POOL_REF_HP and cid == CurveId.CLASSIC and wt <= 0:
                    eq_r = 100
                else:
                    fac = CURVE_PROFILES[cid].regen_mult * eval_dt_coupling(wt, cid)[3]
                    if max_hp > EQUIP_REGEN_REF_HP:
                        fac *= float(np.sqrt(max_hp / float(EQUIP_REGEN_REF_HP)))
                    eq_r = int(eval_curve_factor(100, fac, EQUIP_REGEN_MAX))
                rows.append(
                    {
                        "domain": "equip_regen",
                        "label": f"hp_{max_hp}",
                        "curve": CURVE_NAMES[cid],
                        "mode": f"dt_{wt:+d}",
                        "param_a": float(max_hp),
                        "param_b": float(wt),
                        "value": float(eq_r),
                        "metric": "regen_amt",
                    }
                )

    for water_mode, wname in ((0, "Retail"), (1, "Half"), (2, "None")):
        total = sum(
            ((3 + (clock & 1)) // 2 if water_mode == 1 else (0 if water_mode == 2 else 3))
            for clock in range(100)
        )
        rows.append(
            {
                "domain": "desert_water",
                "label": wname,
                "curve": "All",
                "mode": f"mode_{water_mode}",
                "param_a": 100.0,
                "param_b": 3.0,
                "value": float(total),
                "metric": "drain_100_ticks",
            }
        )

    scales = (0.25, 0.5, 1.0, 2.0, 4.0, 8.0)
    max_cadence_err = 0.0
    for speed_pct in range(50, 305, 5):
        acc = 0
        total_inv = 0.0
        for _ in range(1000):
            idx, acc = select_harmonic_speed_index(2, speed_pct, acc, 1, 5)
            total_inv += 1.0 / scales[idx]
        avg_v = 1000.0 / total_inv
        err = abs(avg_v - (speed_pct / 100.0))
        max_cadence_err = max(max_cadence_err, err)
        rows.append(
            {
                "domain": "harmonic_cadence",
                "label": f"speed_{speed_pct}",
                "curve": "All",
                "mode": "1000_ticks",
                "param_a": speed_pct / 100.0,
                "param_b": avg_v,
                "value": err,
                "metric": "abs_velocity_err",
            }
        )
    return max_cadence_err


def _sim_rates_and_pity(rows: list[dict[str, object]]) -> int:
    violations = sum(
        1
        for denom in range(1, 257)
        for pct in range(25, 525, 25)
        if not (1 <= apply_learn_rate_percent(denom, pct) <= 255)
    )
    assert violations == 0, f"Learn clamp violated {violations} times"

    for slot_name, base_thr in (("Common_1_32", 8), ("Uncommon_1_64", 4), ("Rare_1_128", 2)):
        for mode_name, mult in (
            ("Retail", 1),
            ("Pity", 2),
            ("2x", 2),
            ("3x", 3),
            ("Guaranteed", 256),
        ):
            for cid in range(len(CURVE_NAMES)):
                mech = CURVE_PROFILES[cid].mechanics_rate_mult
                eff_thr = (
                    STEAL_CEILING
                    if mode_name == "Guaranteed"
                    else min(
                        STEAL_CEILING,
                        int(
                            eval_curve_factor(
                                min(STEAL_CEILING, base_thr * mult), mech, STEAL_CEILING
                            )
                        ),
                    )
                )
                prob = eff_thr / float(STEAL_CEILING)
                rows.append(
                    {
                        "domain": "steal",
                        "label": slot_name,
                        "curve": CURVE_NAMES[cid],
                        "mode": mode_name,
                        "param_a": float(eff_thr),
                        "param_b": prob,
                        "value": 1.0 / max(1e-6, prob),
                        "metric": "expected_turns",
                    }
                )

    for lmode, lfn in (
        ("Retail", lambda d, _a: d),
        ("SmoothPity", eval_learn_denom_smooth),
        ("FastPity", eval_learn_denom_fast),
        ("FairModern", eval_learn_denom_fair),
        ("Guaranteed", lambda _d, _a: 1),
    ):
        for attempt in range(5):
            d_eff = lfn(64, attempt)
            rows.append(
                {
                    "domain": "learn",
                    "label": "denom_64",
                    "curve": "Balanced",
                    "mode": f"{lmode}_att_{attempt}",
                    "param_a": float(attempt),
                    "param_b": float(d_eff),
                    "value": 1.0 / float(max(1, d_eff)),
                    "metric": "learn_prob",
                }
            )

    for drop_mult in (1, 2, 3, 5, 10):
        for cid in range(len(CURVE_NAMES)):
            mech = CURVE_PROFILES[cid].mechanics_rate_mult
            eff = int(eval_curve_factor(min(DROP_CEILING, 16 * drop_mult), mech, DROP_CEILING))
            rows.append(
                {
                    "domain": "drop",
                    "label": f"mult_{drop_mult}x",
                    "curve": CURVE_NAMES[cid],
                    "mode": "base_16",
                    "param_a": float(drop_mult),
                    "param_b": float(eff),
                    "value": eff / float(DROP_CEILING),
                    "metric": "drop_prob",
                }
            )

    for emode, base_r in (("Retail", 24), ("2x", 48), ("SmartPity", 56), ("Guaranteed", 64)):
        for cid in range(len(CURVE_NAMES)):
            eff = int(
                eval_curve_factor(base_r, CURVE_PROFILES[cid].mechanics_rate_mult, ESCAPE_CEILING)
            )
            rows.append(
                {
                    "domain": "escape",
                    "label": "non_boss",
                    "curve": CURVE_NAMES[cid],
                    "mode": emode,
                    "param_a": float(base_r),
                    "param_b": float(eff),
                    "value": eff / float(ESCAPE_CEILING),
                    "metric": "escape_prob",
                }
            )
    return violations


def _adjust_master_delta(delta: int, pmode: int) -> int:
    if delta >= 0:
        return delta
    if pmode == 1:
        return -((-delta) // 2)
    if pmode == 2:
        return 0
    if pmode == 3:
        return max(-1, delta)
    return delta


def _sim_masters_and_economy(rows: list[dict[str, object]]) -> None:
    for mname, mhp, map_, mpwr, mdef, magi, mint, blvls in ALL_17_MASTERS:
        deltas = (mhp, map_, mpwr, mdef, magi, mint)
        for pmode, pname in ((0, "Retail"), (1, "HalfPenalty"), (2, "NoPenalty"), (3, "Floor1")):
            rows.append(
                {
                    "domain": "masters_17",
                    "label": mname,
                    "curve": "Balanced",
                    "mode": pname,
                    "param_a": float(blvls),
                    "param_b": float(sum(deltas)),
                    "value": float(sum(_adjust_master_delta(d, pmode) for d in deltas)),
                    "metric": "net_delta_per_lvl",
                }
            )

    for lv in (100, 120, 150, 200, 255):
        for cid in range(len(CURVE_NAMES)):
            exp_val = scale_post_table_exp(lv, 99, 1_000_000, 50_000, 99_999_999, cid)
            rows.append(
                {
                    "domain": "post_table_exp",
                    "label": f"lv_{lv}",
                    "curve": CURVE_NAMES[cid],
                    "mode": "unlocked",
                    "param_a": float(lv),
                    "param_b": 0.0,
                    "value": float(exp_val),
                    "metric": "exp_required",
                }
            )

    for ekind, base_v in (
        ("ShopBuy", 500),
        ("ShopSell", 250),
        ("InnCost", 100),
        ("ApCost", 40),
        ("DragonApCost", 16),
    ):
        for pct in (50, 100, 125, 150, 200):
            cap = 255 if "ApCost" in ekind else 2_000_000_000
            rows.append(
                {
                    "domain": "economy",
                    "label": ekind,
                    "curve": "All",
                    "mode": f"pct_{pct}",
                    "param_a": float(base_v),
                    "param_b": float(pct),
                    "value": float(max(1, min(cap, (base_v * pct) // 100))),
                    "metric": "scaled_price",
                }
            )


def simulate_all_mechanics() -> tuple[pl.DataFrame, dict[str, float]]:
    rows: list[dict[str, object]] = []
    underflows, dragon_summary = _sim_dragon_and_regen(rows)
    max_cadence_err = _sim_field_and_cadence(rows)
    learn_clamp_violations = _sim_rates_and_pity(rows)
    _sim_masters_and_economy(rows)
    mech_df = pl.DataFrame(rows)
    mech_stats = {
        "mech_rows": float(len(mech_df)),
        "dragon_underflows": float(underflows),
        "learn_clamp_violations": float(learn_clamp_violations),
        "max_cadence_err": max_cadence_err,
        "best_dragon_avg_turns": max(t for _, _, t in dragon_summary),
    }
    return mech_df, mech_stats


def write_mechanics_svg(out_path: Path, mech_df: pl.DataFrame) -> None:
    width, height = 1120, 620
    parts: list[str] = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">',
        '<rect width="100%" height="100%" fill="#0f172a"/>',
        '<text x="32" y="38" fill="#f8fafc" font-family="ui-sans-serif,system-ui,sans-serif" font-size="20" font-weight="700">BOF3 Enhanced: Complete Mechanics Simulation Matrix</text>',
        '<text x="32" y="58" fill="#94a3b8" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">8 Dragons AP sustain, harmonic Bresenham speed cadence, steal/learn/drop rates, and all 17 retail Masters</text>',
    ]

    # Panel 1: 8 Dragon forms mean sustain turns
    p1x, p1y, p1w, p1h = 40, 88, 500, 236
    parts.append(
        f'<rect x="{p1x}" y="{p1y}" width="{p1w}" height="{p1h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p1x + 16}" y="{p1y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="13.5" font-weight="600">8 Dragon Forms Mean Sustain Turns (0 Underflows)</text>'
    )
    ds = (
        mech_df.filter(pl.col("domain") == "dragon_sustain")
        .group_by("label")
        .agg(pl.col("value").mean().alias("t"))
        .sort("t", descending=True)
    )
    max_t = max(1.0, float(ds["t"].max()))
    for i, r in enumerate(ds.iter_rows(named=True)):
        bw = (float(r["t"]) / max_t) * 320.0
        ry = p1y + 44 + i * 22
        parts.append(
            f'<text x="{p1x + 88}" y="{ry + 13}" text-anchor="end" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="10.5">{r["label"]}</text>'
        )
        parts.append(
            f'<rect x="{p1x + 96}" y="{ry}" width="{bw:.1f}" height="15" rx="3" fill="#38bdf8"/>'
        )
        parts.append(
            f'<text x="{p1x + 102 + bw:.1f}" y="{ry + 12}" fill="#f8fafc" font-family="ui-monospace,monospace" font-size="10">{r["t"]:.1f}</text>'
        )

    # Panel 2: Harmonic speed cadence velocity error
    p2x, p2y, p2w, p2h = 564, 88, 516, 236
    parts.append(
        f'<rect x="{p2x}" y="{p2y}" width="{p2w}" height="{p2h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p2x + 16}" y="{p2y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="13.5" font-weight="600">Harmonic Speed Cadence Velocity Error (50% to 300%)</text>'
    )
    cad = mech_df.filter(pl.col("domain") == "harmonic_cadence").sort("param_a")
    gx, gy, gw, gh = p2x + 48, p2y + 46, p2w - 72, p2h - 82
    pts = []
    max_e = max(0.01, float(cad["value"].max()))
    for r in cad.iter_rows(named=True):
        px = gx + ((float(r["param_a"]) - 0.5) / 2.5) * gw
        py = gy + gh - (float(r["value"]) / max_e) * gh
        pts.append(f"{px:.1f},{py:.1f}")
    parts.append(f'<line x1="{gx}" y1="{gy + gh}" x2="{gx + gw}" y2="{gy + gh}" stroke="#475569"/>')
    parts.append(
        f'<polyline fill="none" stroke="#34d399" stroke-width="2.2" points="{" ".join(pts)}"/>'
    )
    parts.append(
        f'<text x="{gx}" y="{gy + gh + 18}" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="10">50%</text>'
    )
    parts.append(
        f'<text x="{gx + gw}" y="{gy + gh + 18}" text-anchor="end" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="10">300% (max err {max_e:.4f})</text>'
    )

    # Panel 3: 17 Retail Masters net stat delta under Retail vs NoPenalty
    p3x, p3y, p3w, p3h = 40, 348, 1040, 240
    parts.append(
        f'<rect x="{p3x}" y="{p3y}" width="{p3w}" height="{p3h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p3x + 16}" y="{p3y + 26}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="13.5" font-weight="600">All 17 Retail Masters: Net Stat Delta per Level (Retail vs NoPenalty)</text>'
    )
    ms_r = {
        r["label"]: float(r["value"])
        for r in mech_df.filter(
            (pl.col("domain") == "masters_17") & (pl.col("mode") == "Retail")
        ).iter_rows(named=True)
    }
    ms_n = {
        r["label"]: float(r["value"])
        for r in mech_df.filter(
            (pl.col("domain") == "masters_17") & (pl.col("mode") == "NoPenalty")
        ).iter_rows(named=True)
    }
    zero_y = p3y + 150
    parts.append(
        f'<line x1="{p3x + 32}" y1="{zero_y}" x2="{p3x + p3w - 24}" y2="{zero_y}" stroke="#64748b"/>'
    )
    slot_w = (p3w - 64) / 17.0
    for i, (mname, *_) in enumerate(ALL_17_MASTERS):
        cx = p3x + 36 + i * slot_w
        rv = ms_r[mname]
        nv = ms_n[mname]
        rh = rv * 10.0
        nh = nv * 10.0
        ry = zero_y - rh if rh >= 0 else zero_y
        parts.append(
            f'<rect x="{cx + 2:.1f}" y="{ry:.1f}" width="{slot_w * 0.36:.1f}" height="{max(2.0, abs(rh)):.1f}" rx="2" fill="#f87171"/>'
        )
        parts.append(
            f'<rect x="{cx + 4 + slot_w * 0.36:.1f}" y="{zero_y - nh:.1f}" width="{slot_w * 0.36:.1f}" height="{max(2.0, abs(nh)):.1f}" rx="2" fill="#34d399"/>'
        )
        parts.append(
            f'<text x="{cx + slot_w * 0.4:.1f}" y="{p3y + p3h - 16}" text-anchor="middle" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="8.5">{mname[:6]}</text>'
        )

    parts.append("</svg>")
    svg_text = "\n".join(parts) + "\n"
    ET.fromstring(svg_text)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(svg_text, encoding="utf-8")


def write_mechanics_report(out_path: Path, mech_df: pl.DataFrame, mstats: dict[str, float]) -> None:
    lines = [
        "# Complete BOF3 Enhanced Mechanics Simulation Report",
        "",
        "Generated by `uv run tools/sim_scaling_py.py` alongside `tests/runtime/engine_test_mechanics_sim.cpp`.",
        "",
        "## Invariants and Coverage",
        "",
        "| Metric | Value |",
        "| :--- | ---: |",
        f"| Total mechanics matrix rows | {int(mstats['mech_rows']):,} |",
        f"| Dragon form AP unsigned underflows | {int(mstats['dragon_underflows'])} |",
        f"| Learn denominator byte-clamp violations (`1..255`) | {int(mstats['learn_clamp_violations'])} |",
        f"| Max harmonic cadence velocity error (1000 ticks) | {mstats['max_cadence_err']:.4f} |",
        f"| Peak Dragon form mean sustain turns | {mstats['best_dragon_avg_turns']:.1f} |",
        "",
        "## 8 Dragon Forms Mean AP Sustain",
        "",
        "| Dragon Form | Mean Sustain Turns |",
        "| :--- | ---: |",
    ]
    ds = (
        mech_df.filter(pl.col("domain") == "dragon_sustain")
        .group_by("label")
        .agg(pl.col("value").mean().alias("t"))
        .sort("t", descending=True)
    )
    for r in ds.iter_rows(named=True):
        lines.append(f"| {r['label']} | {r['t']:.2f} |")

    lines += [
        "",
        "## Steal Expected Turns (Balanced Curve)",
        "",
        "| Slot | Mode | Effective Threshold | Single Attempt Prob | Expected Turns |",
        "| :--- | :--- | ---: | ---: | ---: |",
    ]
    st = mech_df.filter((pl.col("domain") == "steal") & (pl.col("curve") == "Balanced"))
    for r in st.iter_rows(named=True):
        lines.append(
            f"| {r['label']} | {r['mode']} | {int(r['param_a'])}/256 | "
            f"{100.0 * float(r['param_b']):.2f}% | {float(r['value']):.2f} |"
        )

    lines += [
        "",
        "## Desert Water Drain (100 Ticks)",
        "",
        "| Mode | Total Drain |",
        "| :--- | ---: |",
    ]
    for r in mech_df.filter(pl.col("domain") == "desert_water").iter_rows(named=True):
        lines.append(f"| {r['label']} | {int(r['value'])} |")

    lines += [
        "",
        "![Complete Mechanics Matrix](../assets/sim_all_mechanics_matrix.svg)",
        "",
    ]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Vectorized BOF3 scaling simulator.")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    args = parser.parse_args()
    root: Path = args.root

    t0 = time.perf_counter()
    parity_rows, int_drift, float_drift = verify_csv_parity(
        root / "docs" / "simulations" / "scaling_matrix.csv"
    )
    full_df, summary_df, metrics = simulate_all_permutations()
    traj_df = simulate_director_trajectories(40)
    mech_df, mech_stats = simulate_all_mechanics()
    elapsed_s = time.perf_counter() - t0

    sim_dir = root / "docs" / "simulations"
    summary_df.write_csv(sim_dir / "py_full_permutation_summary.csv")
    traj_df.write_csv(sim_dir / "py_director_trajectories.csv")
    mech_df.write_csv(sim_dir / "py_mechanics_full_matrix.csv")
    write_svg_dashboard(root / "docs" / "assets" / "sim_presets_and_director.svg", full_df, traj_df)
    write_mechanics_svg(root / "docs" / "assets" / "sim_all_mechanics_matrix.svg", mech_df)
    write_markdown_report(
        sim_dir / "py_preset_sweet_spots.md",
        full_df,
        traj_df,
        parity_rows,
        int_drift,
        float_drift,
        elapsed_s,
        metrics,
    )
    write_mechanics_report(sim_dir / "py_mechanics_report.md", mech_df, mech_stats)
    from sim_full_catalog_py import run_full_catalog_simulation

    cat_stats = run_full_catalog_simulation(root, sys.modules[__name__], full_df, mech_stats)
    elapsed_s = time.perf_counter() - t0

    print(
        f"OK elapsed={elapsed_s:.2f}s parity_rows={parity_rows} int_drift={int_drift} float_drift_2dp={float_drift:.6f}"
    )
    print(
        f"eval_rows={int(metrics['total_eval_rows'])} summary_rows={len(summary_df)} traj_rows={len(traj_df)} mech_rows={int(mech_stats['mech_rows'])}"
    )
    print(
        f"full_enemies={cat_stats['full_enemies']} spells={cat_stats['total_spells']} pve_rows={cat_stats['pve_rows']} spell_rows={cat_stats['spell_rows']} all_en_rows={cat_stats['all_en_rows']} enh_rows={cat_stats['enh_rows']} dt_rows={cat_stats['dt_rows']} spell_uv_rows={cat_stats['spell_uv_rows']} guardrails={'PASS' if cat_stats['guardrails_ok'] else 'FAIL'}"
    )
    print(
        f"dragon_underflows={int(mech_stats['dragon_underflows'])} learn_clamp_bad={int(mech_stats['learn_clamp_violations'])} max_cadence_err={mech_stats['max_cadence_err']:.4f} scripted_mut={cat_stats['scripted_mutations']} boss_death_leaks={cat_stats['boss_death_leaks']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
