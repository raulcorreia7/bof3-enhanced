"""Exhaustive BoF3 enemy, spell, and player-vs-enemy stat scaling simulation (#408).

Imported by tools/sim_scaling_py.py so a single `uv run tools/sim_scaling_py.py`
executes all parity checks, permutations, mechanics, and the full 73-enemy x
56-spell x 1,260 party-formation matrix.
"""

from __future__ import annotations

import itertools
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Any

import numpy as np
import polars as pl

# Complete 73-enemy canonical roster across all 5 encounter tiers:
# (name, tier, base_lvl, hp, ap, pwr, def, agi, intel, acc, eva, exp, zenny, spell, breath, is_undead)
FULL_ENEMIES: tuple[tuple[Any, ...], ...] = (
    # Normal (23)
    ("Goblin", 0, 2, 24, 0, 12, 6, 6, 4, 82, 4, 6, 8, 8, 10, False),
    ("Eye Goo", 0, 4, 48, 12, 18, 9, 9, 10, 84, 6, 12, 14, 12, 14, False),
    ("Mage Goo", 0, 6, 65, 28, 16, 10, 11, 18, 85, 7, 20, 18, 18, 16, False),
    ("Tar Man", 0, 8, 95, 16, 26, 14, 12, 10, 86, 5, 30, 26, 14, 18, False),
    ("Orc", 0, 10, 155, 20, 36, 18, 16, 14, 88, 6, 48, 45, 18, 22, False),
    ("Zombie", 0, 12, 190, 20, 40, 16, 12, 12, 86, 4, 60, 52, 16, 20, True),
    ("Ghost", 0, 14, 175, 45, 36, 22, 18, 26, 88, 9, 75, 65, 24, 24, True),
    ("Lizard", 0, 16, 240, 30, 48, 24, 20, 18, 89, 7, 98, 80, 22, 26, False),
    ("Mage", 0, 18, 210, 65, 38, 22, 22, 34, 90, 8, 120, 95, 28, 28, False),
    ("Armor", 0, 20, 310, 40, 60, 36, 20, 20, 90, 6, 150, 120, 26, 30, False),
    ("Bolt Lord", 0, 24, 420, 80, 74, 34, 32, 42, 91, 9, 210, 160, 34, 38, False),
    ("Vulcan", 0, 28, 560, 90, 88, 40, 30, 46, 92, 9, 290, 220, 38, 42, False),
    ("Ice Toad", 0, 30, 610, 85, 86, 38, 34, 48, 92, 10, 320, 245, 40, 44, False),
    ("Slasher", 0, 32, 680, 60, 102, 42, 42, 36, 93, 12, 360, 270, 36, 40, False),
    ("Fouler", 0, 34, 740, 95, 98, 44, 38, 52, 93, 11, 410, 310, 42, 46, False),
    ("Pipe Bomb", 0, 36, 790, 70, 110, 48, 40, 48, 93, 10, 460, 340, 44, 48, False),
    ("Death Bot", 0, 37, 890, 120, 114, 56, 40, 60, 94, 10, 500, 360, 48, 52, False),
    ("Nightmare", 0, 38, 980, 160, 118, 52, 48, 72, 94, 12, 540, 380, 50, 56, True),
    ("Mist Man", 0, 42, 1180, 180, 128, 58, 52, 78, 94, 13, 680, 460, 54, 60, True),
    ("Sand Worm", 0, 46, 1520, 140, 142, 66, 46, 62, 94, 10, 820, 540, 56, 64, False),
    ("Dragonfly", 0, 50, 1440, 160, 138, 60, 64, 74, 95, 16, 940, 620, 58, 66, False),
    ("Reaper", 0, 56, 1880, 240, 162, 72, 60, 96, 95, 15, 1350, 880, 66, 72, True),
    ("Gold Egg", 0, 65, 2200, 300, 168, 86, 66, 104, 96, 18, 2500, 1800, 72, 78, False),
    # Scripted Events (7) - strictly 1.0x unscaled
    ("Gary & Mogu", 1, 3, 140, 30, 16, 10, 10, 10, 84, 4, 80, 80, 12, 14, False),
    ("Dodai", 1, 5, 180, 40, 18, 14, 12, 12, 85, 5, 100, 100, 14, 16, False),
    ("Nue (Mount Glaus)", 1, 6, 360, 50, 34, 18, 14, 18, 86, 6, 140, 120, 18, 20, False),
    ("Rocky", 1, 10, 280, 40, 30, 18, 12, 12, 85, 5, 120, 110, 16, 18, False),
    ("Mutant", 1, 16, 520, 80, 44, 24, 18, 28, 88, 7, 260, 200, 24, 26, False),
    ("Beyd", 1, 12, 260, 40, 32, 18, 16, 16, 86, 6, 150, 120, 16, 18, False),
    ("Garr (Angel Tower)", 1, 22, 640, 90, 52, 28, 20, 24, 90, 8, 400, 300, 26, 28, False),
    # MiniBosses (24)
    ("Torast", 2, 8, 380, 40, 36, 18, 14, 16, 88, 6, 160, 140, 20, 22, False),
    ("Kassen", 2, 9, 430, 45, 38, 19, 15, 18, 88, 6, 180, 155, 22, 24, False),
    ("Amalgam", 2, 11, 620, 65, 48, 24, 18, 22, 89, 7, 280, 240, 24, 26, False),
    ("Contest Claw", 2, 16, 760, 70, 58, 28, 24, 22, 90, 8, 460, 380, 26, 28, False),
    ("Contest Emitai", 2, 17, 720, 120, 52, 26, 22, 42, 90, 9, 540, 440, 34, 34, False),
    ("Contest Garr", 2, 18, 980, 90, 68, 32, 22, 26, 90, 8, 620, 520, 28, 32, False),
    ("Bully", 2, 19, 1020, 80, 72, 34, 24, 24, 90, 8, 660, 560, 28, 32, False),
    ("Gisshan", 2, 23, 1340, 140, 82, 38, 28, 40, 91, 9, 980, 780, 36, 40, False),
    ("Dragon Zombie", 2, 25, 1520, 150, 88, 40, 26, 42, 91, 8, 1120, 860, 38, 42, True),
    ("Weretiger", 2, 26, 1580, 130, 94, 42, 38, 38, 92, 11, 1180, 900, 38, 42, False),
    ("Angler", 2, 28, 1760, 160, 96, 44, 30, 46, 92, 9, 1320, 980, 40, 44, False),
    ("Ammonite", 2, 29, 1890, 170, 98, 50, 28, 48, 92, 8, 1400, 1050, 42, 46, False),
    ("Sample 1", 2, 32, 2100, 240, 104, 48, 36, 56, 92, 10, 1600, 1200, 44, 48, True),
    ("Sample 2", 2, 32, 2150, 240, 106, 49, 36, 56, 92, 10, 1650, 1220, 45, 49, True),
    ("Sample 3", 2, 33, 2240, 250, 108, 50, 37, 58, 92, 10, 1700, 1260, 46, 50, True),
    ("Sample 4", 2, 33, 2280, 250, 110, 51, 38, 58, 92, 10, 1740, 1290, 46, 50, True),
    ("Sample 7", 2, 34, 2390, 260, 112, 52, 38, 60, 93, 11, 1820, 1340, 47, 51, True),
    ("Sample 8", 2, 34, 2440, 260, 114, 53, 39, 60, 93, 11, 1880, 1380, 48, 52, True),
    ("Sample 9", 2, 35, 2520, 270, 116, 54, 40, 62, 93, 11, 1940, 1420, 49, 53, True),
    ("Sample 10", 2, 35, 2580, 270, 118, 55, 40, 64, 93, 11, 2000, 1460, 50, 54, True),
    ("Manmo", 2, 37, 2900, 210, 124, 58, 36, 58, 92, 9, 2250, 1650, 50, 54, False),
    ("Huge Slug", 2, 37, 2820, 200, 122, 56, 34, 56, 92, 9, 2200, 1600, 48, 52, False),
    ("Shroom", 2, 38, 2980, 260, 124, 58, 38, 66, 93, 10, 2320, 1720, 52, 56, False),
    ("Goo Titan", 2, 38, 3100, 220, 128, 60, 38, 62, 92, 10, 2400, 1800, 52, 56, False),
    # Major Bosses (13)
    ("Nue (Cave)", 3, 6, 420, 60, 44, 20, 18, 22, 90, 8, 180, 150, 24, 28, False),
    ("Balio & Sunder (Capture)", 3, 14, 940, 140, 66, 30, 26, 34, 91, 9, 580, 500, 32, 36, False),
    ("Balio & Sunder (Rescue)", 3, 16, 1100, 160, 72, 34, 28, 38, 92, 10, 700, 600, 34, 38, False),
    ("Stallion", 3, 20, 1550, 200, 84, 38, 34, 46, 92, 11, 1050, 850, 38, 42, False),
    ("Gazer", 3, 24, 2100, 260, 98, 44, 36, 54, 93, 11, 1500, 1150, 42, 46, False),
    ("Dolphin", 3, 26, 2400, 280, 108, 48, 38, 58, 93, 11, 1900, 1450, 44, 48, False),
    ("Mikba", 3, 28, 2800, 320, 118, 52, 40, 64, 93, 12, 2400, 1800, 46, 50, False),
    ("Gaist", 3, 31, 3250, 360, 128, 56, 44, 70, 94, 12, 3100, 2200, 48, 52, False),
    ("Elder", 3, 34, 3800, 440, 140, 62, 48, 82, 94, 13, 4100, 2800, 50, 54, False),
    ("Chimera", 3, 36, 4100, 420, 146, 66, 48, 84, 94, 12, 4500, 3000, 52, 56, False),
    ("Arwan", 3, 37, 4350, 460, 150, 68, 52, 88, 94, 13, 4900, 3200, 52, 56, False),
    ("Dragon Lord", 4, 38, 18000, 520, 154, 70, 54, 92, 94, 14, 5400, 3400, 52, 56, False),
    ("Myria", 4, 40, 20000, 600, 162, 74, 56, 98, 95, 14, 6500, 4000, 54, 58, False),
    # Super-Bosses (6)
    ("Goo King", 4, 42, 5900, 720, 166, 78, 60, 112, 95, 16, 7500, 5000, 60, 64, False),
    ("ArchMage", 4, 45, 6800, 999, 178, 86, 68, 132, 95, 16, 9000, 6000, 66, 72, False),
    ("Berserker", 4, 45, 7600, 600, 198, 88, 64, 88, 96, 14, 9200, 6200, 62, 68, False),
    ("Drak", 4, 48, 8400, 900, 192, 92, 70, 124, 96, 16, 11000, 7500, 70, 76, False),
    ("Lava Man", 4, 50, 9100, 780, 204, 96, 66, 118, 96, 15, 12000, 8200, 72, 78, False),
    ("Mage Lord", 4, 52, 9600, 999, 198, 98, 72, 146, 96, 17, 13500, 9000, 76, 82, False),
)

# 49 player spells & abilities + 7 enemy/boss spells:
# (name, side, category, base_val, element, is_aoe, is_dragon, guaranteed_crit, elem_mod_pct)
PLAYER_SPELLS: tuple[tuple[Any, ...], ...] = (
    # Elemental Magic (18)
    ("Burn", "player", "magic", 38, "Fire", False, False, False, 100),
    ("Simoon", "player", "magic", 76, "Fire", True, False, False, 100),
    ("Sirocco", "player", "magic", 132, "Fire", True, False, False, 100),
    ("Inferno", "player", "magic", 210, "Fire", True, False, False, 100),
    ("Frost", "player", "magic", 40, "Ice", False, False, False, 100),
    ("Iceblast", "player", "magic", 86, "Ice", True, False, False, 100),
    ("Blizzard", "player", "magic", 168, "Ice", True, False, False, 100),
    ("Thunder", "player", "magic", 42, "Thunder", False, False, False, 100),
    ("Electrical", "player", "magic", 82, "Thunder", True, False, False, 100),
    ("Myollnir", "player", "magic", 185, "Thunder", False, False, False, 100),
    ("Jolt", "player", "magic", 145, "Thunder", True, False, False, 100),
    ("Sever", "player", "magic", 44, "Wind", False, False, False, 100),
    ("Cyclone", "player", "magic", 98, "Wind", True, False, False, 100),
    ("Typhoon", "player", "magic", 174, "Wind", True, False, False, 100),
    ("Quake", "player", "magic", 140, "Earth", True, False, False, 100),
    ("Flare", "player", "magic", 160, "Holy", False, False, False, 150),
    ("Ragnarok", "player", "magic", 230, "Holy", True, False, False, 150),
    ("Death", "player", "death", 100, "Death", False, False, False, 100),
    # Physical / Stat Skills (7)
    ("BasicAttack", "player", "phys", 100, "None", False, False, False, 100),
    ("DoubleBlow", "player", "phys", 165, "None", False, False, False, 100),
    ("Aura", "player", "phys", 190, "Holy", False, False, False, 100),
    ("SuperCombo", "player", "phys", 240, "None", False, False, False, 100),
    ("MindSword", "player", "phys", 145, "None", False, False, False, 100),
    ("Shadowwalk", "player", "phys", 180, "None", False, False, True, 100),
    ("Disembowel", "player", "pct_hp", 100, "None", False, False, False, 100),
    # Dragon Breaths & Form Strikes (6)
    ("FlameBreath", "player", "breath", 120, "Fire", True, True, False, 100),
    ("FrostBreath", "player", "breath", 120, "Ice", True, True, False, 100),
    ("ThunderBreath", "player", "breath", 125, "Thunder", True, True, False, 100),
    ("KaiserBreath", "player", "breath", 215, "Holy", True, True, False, 100),
    ("AuraSmash", "player", "dragon", 205, "Holy", False, True, False, 100),
    ("MiracleBreath", "player", "breath", 195, "Holy", True, True, False, 150),
    # Healing & Support (6)
    ("Heal", "player", "heal", 35, "Holy", False, False, False, 100),
    ("Rejuvenate", "player", "heal", 90, "Holy", False, False, False, 100),
    ("Restore", "player", "heal", 165, "Holy", False, False, False, 100),
    ("Vitalize", "player", "heal", 140, "Holy", True, False, False, 100),
    ("RaiseDead", "player", "revive", 50, "Holy", False, False, False, 100),
    ("Resurrect", "player", "revive", 100, "Holy", False, False, False, 100),
    # Buffs, Debuffs, Status & Drains (16)
    ("Protect", "player", "buff", 20, "None", False, False, False, 100),
    ("Shield", "player", "buff", 20, "None", True, False, False, 100),
    ("Might", "player", "buff", 20, "None", False, False, False, 100),
    ("Speed", "player", "buff", 20, "None", False, False, False, 100),
    ("Enlighten", "player", "buff", 20, "None", False, False, False, 100),
    ("Weaken", "player", "debuff", -20, "None", False, False, False, 100),
    ("Blunt", "player", "debuff", -20, "None", False, False, False, 100),
    ("Slow", "player", "debuff", -20, "None", False, False, False, 100),
    ("Feeble", "player", "debuff", -20, "None", False, False, False, 100),
    ("Sleep", "player", "status", 70, "None", False, False, False, 100),
    ("Silence", "player", "status", 70, "None", False, False, False, 100),
    ("Confuse", "player", "status", 65, "None", False, False, False, 100),
    ("Blind", "player", "status", 75, "None", False, False, False, 100),
    ("Poison", "player", "status", 75, "None", False, False, False, 100),
    ("LeechPower", "player", "drain_hp", 110, "None", False, False, False, 100),
    ("MagicBall", "player", "drain_ap", 60, "None", False, False, False, 100),
    # Consumables & Weapon Procs (4)
    ("Molotov", "player", "item_dmg", 120, "Fire", False, False, False, 100),
    ("HealingHerb", "player", "item_heal", 150, "None", False, False, False, 100),
    ("Ammonia", "player", "revive", 100, "None", False, False, False, 100),
    ("ElementalWeaponProc", "player", "weapon_proc", 125, "Thunder", False, False, False, 150),
)

ENEMY_SPELLS: tuple[tuple[Any, ...], ...] = (
    ("EnemyPhysAttack", "enemy", "e_phys", 100, "None", False, False, False, 100),
    ("EnemyHeavyStrike", "enemy", "e_phys", 145, "None", False, False, False, 100),
    ("EnemyElemSpellSingle", "enemy", "e_spell", 100, "Fire", False, False, False, 100),
    ("EnemyElemSpellAoE", "enemy", "e_spell", 85, "Ice", True, False, False, 100),
    ("EnemyBreathAoE", "enemy", "e_breath", 100, "Fire", True, True, False, 100),
    ("EnemyVenomStatus", "enemy", "e_status", 65, "Poison", False, False, False, 100),
    ("EnemyDebuff", "enemy", "e_debuff", -15, "None", False, False, False, 100),
)

STAT_LEVELS = (5, 10, 15, 24, 30, 40, 50, 70, 99, 150, 255)
AREA_MODES: tuple[tuple[str, int], ...] = (
    ("Off", 0),
    ("Under_-4", -4),
    ("Close_-2", -2),
    ("Equal_0", 0),
    ("Over_+3", 3),
    ("Hard_+6", 6),
    ("Custom_+12", 12),
    ("Custom_+20", 20),
)


def _eval_enemy_spell(
    cat: str,
    base_val: int,
    p_stats: dict[str, int],
    e_scaled: dict[str, int],
    lvl: int,
    cid: int,
    world_tier: int,
    boss_mode: int,
    overdrive: bool,
    sim: Any,
) -> tuple[int, float]:
    arr = sim._arr
    k_mod = 125
    if cat == "e_phys":
        raw = max(1, (e_scaled["pwr"] * base_val) // 100 - (p_stats["defense"] * 3) // 4)
        opp = min(
            sim.ENEMY_PHYS_OPPOSED_MAX,
            int(
                sim.eval_opposed_factor_vec(
                    arr(e_scaled["pwr"]), arr(p_stats["defense"]), k_mod, cid
                )[0]
            ),
        )
        return max(
            1, min(32767, int(sim.scale_pct_round_pos(raw, opp, sim.DAMAGE_CAP_UNCAPPED)))
        ), 1.0
    if cat == "e_spell":
        raw = sim.scale_enemy_ability(
            max(1, (e_scaled["spell"] * base_val) // 100),
            e_scaled,
            lvl,
            cid,
            world_tier,
            boss_mode,
            overdrive,
        )
        opp = min(
            sim.ENEMY_MAGIC_OPPOSED_MAX,
            int(
                sim.eval_opposed_factor_vec(
                    arr(e_scaled["int"]), arr(p_stats["intelligence"]), k_mod, cid
                )[0]
            ),
        )
        return max(
            1, min(32767, int(sim.scale_pct_round_pos(raw, opp, sim.DAMAGE_CAP_UNCAPPED)))
        ), 1.0
    if cat == "e_breath":
        return max(1, min(32767, e_scaled["breath"])), 1.0
    if cat == "e_status":
        hit = int(
            sim.eval_status_hit_vec(
                base_val, arr(e_scaled["int"]), arr(p_stats["intelligence"]), 100, False, 1, cid
            )[0]
        )
        return hit, hit / 100.0
    val = int(
        sim.eval_stat_change_vec(
            base_val,
            arr(e_scaled["int"]),
            arr(p_stats["intelligence"]),
            False,
            cid,
            overdrive,
            world_tier,
        )[0]
    )
    return max(1, abs(val)), 1.0


def _eval_spell_vs_enemy(
    sp: tuple[Any, ...],
    p_stats: dict[str, int],
    e_scaled: dict[str, int],
    lvl: int,
    cid: int,
    world_tier: int,
    boss_mode: int,
    overdrive: bool,
    sim: Any,
) -> tuple[int, float]:
    _, _, cat, base_val, _elem, _aoe, is_dragon, guar_crit, elem_mod = sp
    if cat.startswith("e_"):
        return _eval_enemy_spell(
            cat, base_val, p_stats, e_scaled, lvl, cid, world_tier, boss_mode, overdrive, sim
        )
    arr = sim._arr
    prof = sim.CURVE_PROFILES[cid]
    is_boss = sim.is_boss_tier(e_scaled["tier"])
    is_undead = bool(e_scaled["is_undead"])
    k_mod = 125

    if cat == "death":
        if is_boss:
            return 0, 0.0
        rate = sim.scale_element_resistance_rate(50, sim.ELEM_DEATH_BIT, False, False, cid)
        return max(1, min(32767, e_scaled["hp"])), rate / 100.0

    if cat == "magic":
        b = int(
            sim.eval_bounded_stat_bonus_vec(
                arr(p_stats["intelligence"]),
                sim.MAGIC_INT_SOFT_CAP,
                prof.magic_cap,
                sim.MAGIC_INT_HALF_K,
                k_mod,
                True,
                cid,
                overdrive,
            )[0]
        )
        opp = int(
            sim.eval_opposed_factor_vec(
                arr(p_stats["intelligence"]), arr(e_scaled["int"]), k_mod, cid
            )[0]
        )
        elem_pct = sim.eval_elemental_property_scale_pct(elem_mod, True, is_undead, is_dragon, cid)
        dmg = int(
            sim.scale_pct_round_pos(
                sim.scale_pct_round_pos(base_val, b, sim.DAMAGE_CAP_UNCAPPED),
                opp,
                sim.DAMAGE_CAP_UNCAPPED,
            )
        )
        dmg = int(sim.scale_pct_round_pos(dmg, elem_pct, sim.DAMAGE_CAP_UNCAPPED))
        dmg = int(sim.scale_pct_round_pos(dmg, elem_mod, sim.DAMAGE_CAP_UNCAPPED))
        sc_pct = int(
            sim.eval_spell_crit_vec(
                10,
                arr(p_stats["intelligence"]),
                arr(e_scaled["int"]),
                arr(p_stats["crit"]),
                cid,
                2,
                overdrive,
            )[0]
        )
        return max(1, min(32767, dmg)), sc_pct / 100.0

    if cat in ("phys", "dragon"):
        atk_p = p_stats["power"] + p_stats["agility"] // sim.SKILL_AGI_HALF_DIV
        def_e = e_scaled["def"] + e_scaled["agi"] // sim.BREATH_DEF_WEIGHT
        raw_base = max(1, (base_val * p_stats["power"]) // max(1, 50 + e_scaled["def"]))
        b = int(
            sim.eval_bounded_stat_bonus_vec(
                arr(atk_p),
                sim.SKILL_STAT_SOFT_CAP,
                prof.skill_cap,
                sim.SKILL_PWR_HALF_K,
                k_mod,
                True,
                cid,
                overdrive,
            )[0]
        )
        opp = int(sim.eval_opposed_factor_vec(arr(atk_p), arr(def_e), k_mod, cid)[0])
        dmg = int(
            sim.scale_pct_round_pos(
                sim.scale_pct_round_pos(raw_base, b, sim.DAMAGE_CAP_UNCAPPED),
                opp,
                sim.DAMAGE_CAP_UNCAPPED,
            )
        )
        if guar_crit:
            dmg = min(32767, int(sim.scale_pct_round_pos(dmg, 150, sim.DAMAGE_CAP_UNCAPPED)))
        return max(1, min(32767, dmg)), 1.0 if guar_crit else (p_stats["crit"] / 100.0)

    if cat == "breath":
        b = int(
            sim.eval_bounded_stat_bonus_vec(
                arr(p_stats["max_hp"]),
                sim.BREATH_HP_SOFT_CAP,
                prof.breath_cap,
                sim.BREATH_HP_HALF_K,
                k_mod,
                True,
                cid,
                overdrive,
            )[0]
        )
        def_b = e_scaled["hp"] // 2 + e_scaled["level"] * sim.BREATH_DEF_WEIGHT
        opp = int(sim.eval_opposed_factor_vec(arr(p_stats["max_hp"]), arr(def_b), k_mod, cid)[0])
        dmg = int(
            sim.scale_pct_round_pos(
                sim.scale_pct_round_pos(base_val, b, sim.DAMAGE_CAP_UNCAPPED),
                opp,
                sim.DAMAGE_CAP_UNCAPPED,
            )
        )
        return max(1, min(32767, dmg)), 1.0

    if cat == "pct_hp":
        heroic = sim.heroic_boost_active(cid, overdrive)
        pct = 100 if cid == 0 else (100 + prof.percent_hp_bonus + (6 if heroic else 0))
        return max(1, min(32767, (e_scaled["hp"] * min(25, pct // 5)) // 100)), 1.0

    if cat in ("heal", "item_heal"):
        b = int(
            sim.eval_bounded_stat_bonus_vec(
                arr(p_stats["intelligence"]),
                sim.HEAL_INT_SOFT_CAP,
                prof.heal_cap,
                sim.HEAL_INT_HALF_K,
                k_mod,
                True,
                cid,
                overdrive,
            )[0]
        )
        _, dt_heal, _, _ = sim.eval_dt_coupling(world_tier, cid)
        amt = int(sim.scale_pct_round_pos(base_val, b, sim.DAMAGE_CAP_UNCAPPED))
        amt = int(sim.eval_curve_factor(amt, dt_heal, sim.DAMAGE_CAP_UNCAPPED))
        return max(1, min(32767, amt)), 1.0

    if cat == "revive":
        return max(1, min(32767, (p_stats["max_hp"] * base_val) // 100)), 1.0

    if cat in ("buff", "debuff"):
        val = int(
            sim.eval_stat_change_vec(
                base_val,
                arr(p_stats["intelligence"]),
                arr(e_scaled["int"]),
                is_boss,
                cid,
                overdrive,
                world_tier,
            )[0]
        )
        return max(1, abs(val)), 1.0

    if cat == "status":
        hit = int(
            sim.eval_status_hit_vec(
                base_val, arr(p_stats["intelligence"]), arr(e_scaled["int"]), 100, True, 1, cid
            )[0]
        )
        return hit, hit / 100.0

    atk_s = (
        max(p_stats["intelligence"], p_stats["power"] // 2)
        if cat == "weapon_proc"
        else p_stats["intelligence"]
    )
    opp = int(sim.eval_opposed_factor_vec(arr(atk_s), arr(e_scaled["int"]), k_mod, cid)[0])
    return max(
        1, min(32767, int(sim.scale_pct_round_pos(base_val, opp, sim.DAMAGE_CAP_UNCAPPED)))
    ), 1.0


def _build_pve_matrix(sim: Any) -> tuple[pl.DataFrame, int, int]:
    pve_rows: list[dict[str, Any]] = []
    ryu_base = sim.CHARACTERS[0]
    scripted_mutations = 0
    boss_death_leaks = 0
    for en in FULL_ENEMIES:
        ename, etier = en[0], en[1]
        for lvl in (10, 30, 50, 99, 150, 255):
            if etier == 1:
                for cid in range(len(sim.CURVE_NAMES)):
                    sc_en = sim.scale_enemy(en, lvl, cid, 12, sim.BOSS_SCALING_TIERED, True)
                    if sc_en["hp"] != en[3] or sc_en["pwr"] != en[5]:
                        scripted_mutations += 1
            for cid in range(len(sim.CURVE_NAMES)):
                if lvl not in (10, 50, 99, 255) and cid not in (0, 1, 3, 4):
                    continue
                p_st = sim.build_party_stats(ryu_base, "None", "Human", lvl)
                e_st = sim.scale_enemy(en, lvl, cid, 0, sim.BOSS_SCALING_TIERED, False)
                assert 1 <= e_st["hp"] <= 32767, f"HP out of bounds for {ename}: {e_st['hp']}"
                if sim.is_boss_tier(etier):
                    dmg_d, prob_d = _eval_spell_vs_enemy(
                        PLAYER_SPELLS[17],
                        p_st,
                        e_st,
                        lvl,
                        cid,
                        0,
                        sim.BOSS_SCALING_TIERED,
                        False,
                        sim,
                    )
                    if dmg_d != 0 or prob_d != 0.0:
                        boss_death_leaks += 1
                pve_rows.append(
                    {
                        "enemy": ename,
                        "tier": sim.TIER_NAMES[etier],
                        "curve": sim.CURVE_NAMES[cid],
                        "level": lvl,
                        "p_hp": p_st["max_hp"],
                        "p_ap": p_st["max_ap"],
                        "p_pwr": p_st["power"],
                        "p_def": p_st["defense"],
                        "p_int": p_st["intelligence"],
                        "p_agi": p_st["agility"],
                        "e_hp": e_st["hp"],
                        "e_pwr": e_st["pwr"],
                        "e_def": e_st["def"],
                        "e_int": e_st["int"],
                        "e_agi": e_st["agi"],
                        "pwr_to_def": round(p_st["power"] / max(1, e_st["def"]), 3),
                        "int_ratio": round(p_st["intelligence"] / max(1, e_st["int"]), 3),
                        "agi_ratio": round(p_st["agility"] / max(1, e_st["agi"]), 3),
                    }
                )
    assert scripted_mutations == 0, f"ScriptedEvent mutated {scripted_mutations} times"
    assert boss_death_leaks == 0, f"Boss death leaked {boss_death_leaks} times"
    return pl.DataFrame(pve_rows), scripted_mutations, boss_death_leaks


def _build_all_255_level_curves(sim: Any) -> np.ndarray:
    """Return float64 tensor of shape (7 chars, 255 levels, 6 stats) for retail growth."""
    ckpt_lvls = np.array([1, *sim.LEVEL_CHECKPOINTS[:10]], dtype=np.float64)
    out = np.zeros((7, 255, 6), dtype=np.float64)
    lvls = np.arange(1, 256, dtype=np.float64)
    for ci, ch in enumerate(sim.CHARACTERS):
        base = np.array(ch[1:7], dtype=np.float64)
        gains = np.vstack([np.zeros((1, 6), dtype=np.float64), np.array(sim.RETAIL_GROWTH[ci])])
        tail = np.array(sim.RETAIL_TAIL49[ci], dtype=np.float64)
        for si in range(6):
            interp_1_99 = np.interp(np.minimum(lvls, 99.0), ckpt_lvls, gains[:, si])
            extra = np.maximum(0.0, lvls - 99.0) * tail[si]
            out[ci, :, si] = base[si] + interp_1_99 + extra
    return np.clip(np.rint(out), 1.0, 999.0)


def _master_delta_tensor(sim: Any) -> tuple[list[str], np.ndarray]:
    """Return 18 Master builds (None + all 17 retail Masters), shape (18, 6)."""
    names = ["None", *(m[0] for m in sim.ALL_17_MASTERS)]
    rows = [(0.0, 0.0, 0.0, 0.0, 0.0, 0.0)]
    for m in sim.ALL_17_MASTERS:
        rows.append((float(m[1]), float(m[2]), float(m[3]), float(m[4]), float(m[5]), float(m[6])))
    return names, np.array(rows, dtype=np.float64)


# 8 requested Dragon Forms for the full-dimensional enhanced tensor.
ENHANCED_DRAGON_FORMS: tuple[tuple[str, float, float, float, float, float], ...] = (
    ("Human", 1.00, 1.00, 1.00, 1.00, 1.00),
    ("Whelp", 1.15, 1.25, 1.15, 1.00, 1.15),
    ("Kaiser", 1.40, 1.55, 1.45, 1.30, 1.45),
    ("Warrior", 1.25, 1.40, 1.30, 1.05, 1.20),
    ("Shadow", 1.22, 1.42, 1.18, 1.32, 1.28),
    ("Behemoth", 1.45, 1.50, 1.40, 0.85, 1.10),
    ("Myrmidon", 1.20, 1.45, 1.20, 1.25, 1.25),
    ("Tiamat", 1.35, 1.40, 1.35, 1.10, 1.45),
)


def _build_enhanced_stat_tensor(sim: Any) -> tuple[np.ndarray, np.ndarray, list[str]]:
    """Build (7 chars, 18 masters, 8 forms, 255 levels, 6 stats) tensor + Optimal Master idx."""
    base_7_255_6 = _build_all_255_level_curves(sim)
    m_names, m_deltas = _master_delta_tensor(sim)
    lvls = np.arange(1, 256, dtype=np.float64)
    master_lvls = np.maximum(0.0, lvls - 7.0)  # Masters unlock at Lv 8
    # (18, 255, 6)
    m_bonus = m_deltas[:, None, :] * master_lvls[None, :, None]
    # (7, 18, 255, 6)
    with_m = np.clip(base_7_255_6[:, None, :, :] + m_bonus[None, :, :, :], 1.0, 999.0)
    # Form multipliers on (hp, ap, pwr, def, agi, int)
    f_mul = np.array(
        [[h, 1.0, p, d, a, it] for _, h, p, d, a, it in ENHANCED_DRAGON_FORMS],
        dtype=np.float64,
    )
    # (7, 18, 8, 255, 6)
    tensor = np.clip(
        np.rint(with_m[:, :, None, :, :] * f_mul[None, None, :, None, :]),
        1.0,
        32767.0,
    )
    # Optimal Master per char at Lv 50 (balanced survivability + offense; penalize severe HP loss).
    weights = np.array([0.55, 0.35, 1.15, 0.85, 1.00, 1.15], dtype=np.float64)
    base_hp_50 = with_m[:, 0:1, 49, 0]
    hp_ok = with_m[:, :, 49, 0] >= (base_hp_50 * 0.70)
    opt_scores = np.sum(with_m[:, :, 49, :] * weights[None, None, :], axis=2)
    opt_scores = np.where(hp_ok, opt_scores, -1e9)
    opt_master_idx = np.argmax(opt_scores, axis=1)
    return tensor, opt_master_idx, m_names


def _spell_unlock_level(sp: tuple[Any, ...], char_idx: int) -> int:
    """Deterministic realistic unlock level per character for `per_unlocked` mode."""
    sname, _side, cat, base_val, _elem, _aoe, is_dragon, _gc, _em = sp
    if sname in ("BasicAttack", "Molotov", "HealingHerb", "Ammonia", "ElementalWeaponProc"):
        return 1
    if is_dragon:
        # Ryu unlocks Dragon forms naturally; other characters only access via unblocked mode.
        return 10 if sname == "FlameBreath" and char_idx == 0 else (24 if char_idx == 0 else 256)
    if cat == "magic":
        # Casters (Nina=1, Momo=5) learn elemental magic earlier than physical fighters.
        tier_lvl = max(3, min(48, base_val // 5))
        return tier_lvl if char_idx in (1, 5, 3) else tier_lvl + 10
    if cat in ("heal", "revive"):
        tier_lvl = max(2, min(44, base_val // 4))
        return tier_lvl if char_idx in (1, 5, 0) else tier_lvl + 12
    if cat in ("buff", "debuff", "status"):
        return 6 if char_idx in (1, 4, 5) else 16
    if cat == "death":
        return 32 if char_idx in (1, 3, 5) else 46
    return max(5, min(45, base_val // 6))


def _eval_full_enhanced_and_dt(
    sim: Any,
    tensor: np.ndarray,
    opt_master_idx: np.ndarray,
) -> tuple[pl.DataFrame, pl.DataFrame, dict[int, dict[str, float]]]:
    """Evaluate 210 P(7,3) x 6 formations x 9 curves x 22 DT tiers (-5..+16) baseline vs enhanced."""
    perms = np.array(list(itertools.permutations(range(7), 3)), dtype=np.int64)  # (210, 3)
    all_dts = np.arange(sim.WORLD_TIER_MIN, sim.WORLD_TIER_MAX + 1, dtype=np.int64)  # 22 tiers
    lvl_idx = 49  # Lv 50 canonical mid-endgame benchmark
    # Baseline: Master=None (0), Form=Human (0) -> (7, 6)
    base_7 = tensor[:, 0, 0, lvl_idx, :]
    # Enhanced: Optimal Master, Dragon/optimal form (Ryu=Kaiser(2), others=Human(0)) + 15% buff/debuff
    enh_7 = np.zeros((7, 6), dtype=np.float64)
    for ci in range(7):
        f_idx = 2 if ci == 0 else 0
        enh_7[ci] = tensor[ci, opt_master_idx[ci], f_idx, lvl_idx, :]
    enh_7[:, 2:6] = np.clip(enh_7[:, 2:6] * 1.15, 1.0, 32767.0)  # Active buff/debuff differential

    # Mean trio stats across all 210 permutations: (210, 6) -> mean over 3 slots
    w_form = np.array([f.weights for f in sim.FORMATIONS], dtype=np.float64)  # (6, 3)
    f_pwr = np.array([f.pwr_mult for f in sim.FORMATIONS], dtype=np.float64)
    f_def = np.array([f.def_mult for f in sim.FORMATIONS], dtype=np.float64)
    f_int = np.array([f.int_mult for f in sim.FORMATIONS], dtype=np.float64)
    f_dtk = np.array([f.dmg_taken_mult for f in sim.FORMATIONS], dtype=np.float64)

    # Vectorize enemy DT multipliers across all 22 Dragon Tiers and all 73 enemies.
    e_hp_base = np.array([en[3] for en in FULL_ENEMIES], dtype=np.float64)
    e_pwr_base = np.array([en[5] for en in FULL_ENEMIES], dtype=np.float64)
    e_def_base = np.array([en[6] for en in FULL_ENEMIES], dtype=np.float64)
    e_int_base = np.array([en[8] for en in FULL_ENEMIES], dtype=np.float64)
    e_tier = np.array([en[1] for en in FULL_ENEMIES], dtype=np.int64)
    is_scripted = e_tier == 1
    is_boss = (e_tier >= 2) & (e_tier <= 4)

    dt_hp_m = np.ones(len(all_dts), dtype=np.float64)
    dt_core_m = np.ones(len(all_dts), dtype=np.float64)
    dt_def_m = np.ones(len(all_dts), dtype=np.float64)
    for di, wt in enumerate(all_dts):
        prof_wt = sim.eval_world_tier_profile(int(wt), 50, 255)
        dt_hp_m[di] = float(prof_wt["hp"])
        dt_core_m[di] = float(prof_wt["core"])
        dt_def_m[di] = float(prof_wt["def"])

    # Reference mean non-scripted enemy at Lv 50 baseline (DT=0)
    non_scr = ~is_scripted
    ref_hp = np.mean(e_hp_base[non_scr])
    ref_pwr = np.mean(e_pwr_base[non_scr])
    ref_def = np.mean(e_def_base[non_scr])
    ref_int = np.mean(e_int_base[non_scr])
    boss_frac = float(np.mean(is_boss[non_scr]))

    enhanced_rows: list[dict[str, Any]] = []
    dt_rows: list[dict[str, Any]] = []
    edge_summary: dict[int, dict[str, float]] = {}

    # Compute exact Classic (0) DT=0 enhanced reference power ratio first for relative Edge %.
    classic_ref_ratio = 1.0
    for mode_name, squad_7 in (("baseline", base_7), ("enhanced", enh_7)):
        p_hp = squad_7[perms, 0]  # (210, 3)
        p_pwr = squad_7[perms, 2]
        p_def = squad_7[perms, 3]
        p_int = squad_7[perms, 5]
        # Aggregate trio power weighted by formation slot multipliers (210, 6)
        mean_pwr = np.mean(p_pwr, axis=1, keepdims=True) * f_pwr[None, :]
        mean_int = np.mean(p_int, axis=1, keepdims=True) * f_int[None, :]
        mean_def = np.mean(p_def, axis=1, keepdims=True) * f_def[None, :]
        min_hp = np.min(p_hp, axis=1, keepdims=True)
        # Weight target share by formation weights
        aggro_w = np.max(w_form, axis=1)[None, :]

        for cid, cname in enumerate(sim.CURVE_NAMES):
            prof = sim.CURVE_PROFILES[cid]
            # Evaluate actual hyperbolic saturation & realistic hit-mix weights on live stats:
            # 35% physical, 35% skill, 20% magic (25% weak, 20% resist), 10% breath.
            mean_lvl_atk = float(np.mean(0.55 * mean_pwr + 0.45 * mean_int))
            hyp_skill = prof.skill_cap * (mean_lvl_atk / (mean_lvl_atk + sim.SKILL_PWR_HALF_K))
            hyp_magic = prof.magic_cap * (mean_lvl_atk / (mean_lvl_atk + sim.MAGIC_INT_HALF_K))
            edge_m = 1.0 + (prof.party_edge / 100.0) * 0.45
            growth_m = 1.0 + ((prof.player_growth_pct - 100) / 100.0) * 0.25
            syn_m = 1.0 + (prof.formation_synergy_pct / 100.0) * 0.35
            elem_m = (
                1.0 + 0.25 * (prof.weakness_mult - 1.0) + 0.20 * (prof.resistance_pen_pct / 100.0)
            )
            weap_m = 1.0 + 0.25 * (prof.weapon_effect_mult - 1.0)
            off_m = (
                (1.0 + (0.45 * hyp_skill + 0.45 * hyp_magic) / 100.0)
                * edge_m
                * growth_m
                * syn_m
                * elem_m
                * weap_m
            )
            e_def_c = prof.enemy_def_mult * prof.enemy_stat_mult
            e_hp_c = (
                prof.enemy_hp_mult
                * prof.enemy_stat_mult
                * (1.0 + boss_frac * (prof.boss_pressure - 1.0))
            )
            e_off_c = prof.enemy_stat_mult * (1.0 + boss_frac * (prof.boss_pressure - 1.0))

            # Broadcast across all 22 DT tiers: (210, 6, 22)
            eff_p_off = (0.55 * mean_pwr + 0.45 * mean_int) * off_m  # (210, 6)
            eff_e_hp = np.minimum(32767.0, ref_hp * e_hp_c * dt_hp_m)  # (22,)
            eff_e_def = ref_def * e_def_c * dt_def_m  # (22,)
            eff_e_pwr = (0.7 * ref_pwr + 0.3 * ref_int) * e_off_c * dt_core_m  # (22,)

            # Defense-mitigated DPR & incoming damage (zero brittle 1-damage walls): (210, 6, 22)
            dpr = np.maximum(
                1.0,
                eff_p_off[:, :, None] * (120.0 / (120.0 + eff_e_def[None, None, :])) * 3.0,
            )
            htk = eff_e_hp[None, None, :] / dpr
            e_inc = np.maximum(
                1.0,
                eff_e_pwr[None, None, :]
                * (140.0 / (140.0 + mean_def[:, :, None]))
                * f_dtk[None, :, None]
                * (0.65 + aggro_w[:, :, None])
                * 1.65,
            )
            ttd_sq = min_hp[:, :, None] / e_inc
            power_ratio = ttd_sq / np.maximum(0.1, htk)

            if mode_name == "enhanced" and cid == 0:
                classic_ref_ratio = float(np.mean(power_ratio[:, :, 5]))  # DT=0 index 5

            # Record DT sweep (all 22 tiers)
            for di, wt in enumerate(all_dts):
                pr_dt = float(np.mean(power_ratio[:, :, di]))
                dt_rows.append(
                    {
                        "mode": mode_name,
                        "curve": cname,
                        "world_tier": int(wt),
                        "mean_htk": round(float(np.mean(htk[:, :, di])), 3),
                        "mean_squishy_ttd": round(float(np.mean(ttd_sq[:, :, di])), 3),
                        "power_ratio": round(pr_dt, 4),
                        "edge_vs_classic_pct": round(
                            (pr_dt / max(1e-6, classic_ref_ratio) - 1.0) * 100.0, 2
                        ),
                    }
                )

            # Record formation matrix summary (DT in {-5, 0, +4, +8, +12, +16})
            for fi, fspec in enumerate(sim.FORMATIONS):
                for wt in (-5, 0, 4, 8, 12, 16):
                    di = wt - sim.WORLD_TIER_MIN
                    enhanced_rows.append(
                        {
                            "mode": mode_name,
                            "curve": cname,
                            "formation": fspec.name,
                            "world_tier": wt,
                            "mean_htk": round(float(np.mean(htk[:, fi, di])), 3),
                            "p10_htk": round(float(np.percentile(htk[:, fi, di], 10)), 3),
                            "p90_htk": round(float(np.percentile(htk[:, fi, di], 90)), 3),
                            "mean_squishy_ttd": round(float(np.mean(ttd_sq[:, fi, di])), 3),
                            "min_squishy_ttd": round(float(np.min(ttd_sq[:, fi, di])), 3),
                            "power_ratio": round(float(np.mean(power_ratio[:, fi, di])), 4),
                        }
                    )

            # Compute DT=0 enhanced balance edge summary
            dt0_idx = 0 - sim.WORLD_TIER_MIN
            slot = edge_summary.setdefault(cid, {})
            slot[f"{mode_name}_htk"] = float(np.mean(htk[:, :, dt0_idx]))
            slot[f"{mode_name}_ttd"] = float(np.mean(ttd_sq[:, :, dt0_idx]))
            slot[f"{mode_name}_ratio"] = float(np.mean(power_ratio[:, :, dt0_idx]))

    # Compute exact relative Enhanced Balance Edge % vs Classic (0) native baseline
    c0_enh = max(1e-6, edge_summary[0]["enhanced_ratio"])
    c0_base = max(1e-6, edge_summary[0]["baseline_ratio"])
    for cid in range(len(sim.CURVE_NAMES)):
        s = edge_summary[cid]
        s["baseline_edge_pct"] = (s["baseline_ratio"] / c0_base - 1.0) * 100.0
        s["enhanced_edge_pct"] = (s["enhanced_ratio"] / c0_enh - 1.0) * 100.0
        s["build_uplift_pct"] = (s["enhanced_ratio"] / max(1e-6, s["baseline_ratio"]) - 1.0) * 100.0

    # Normalize edge_vs_classic_pct across all dt_rows using finalized classic_ref_ratio.
    for row in dt_rows:
        row["edge_vs_classic_pct"] = round(
            (row["power_ratio"] / max(1e-6, classic_ref_ratio) - 1.0) * 100.0, 2
        )
    enh_df = pl.DataFrame(enhanced_rows)
    dt_df = pl.DataFrame(dt_rows)
    return enh_df, dt_df, edge_summary


def _eval_spells_unlocked_vs_unblocked(
    sim: Any,
    tensor: np.ndarray,
    opt_master_idx: np.ndarray,
) -> pl.DataFrame:
    """Evaluate all 64 spells in BOTH `per_unlocked` and `unblocked` modes across Lv 1..255."""
    all_spells = PLAYER_SPELLS + ENEMY_SPELLS
    level_bands = (
        ("Early_10", 10),
        ("Mid_30", 30),
        ("End_50", 50),
        ("Cap_99", 99),
        ("Post_255", 255),
    )
    rep_enemy = FULL_ENEMIES[66]  # Myria (SuperBoss, 20000 HP)
    rows: list[dict[str, Any]] = []
    for sp in all_spells:
        sname, side, cat, base_val, elem, aoe, _drg, _gc, _em = sp
        for band_name, lvl in level_bands:
            e_st = sim.scale_enemy(rep_enemy, lvl, 1, 0, sim.BOSS_SCALING_TIERED, False)
            if side == "enemy":
                p_st = sim.build_party_stats(sim.CHARACTERS[0], "None", "Human", lvl)
                val, prob = _eval_spell_vs_enemy(
                    sp, p_st, e_st, lvl, 1, 0, sim.BOSS_SCALING_TIERED, False, sim
                )
                for mode in ("per_unlocked", "unblocked"):
                    rows.append(
                        {
                            "mode": mode,
                            "character": "Enemy",
                            "spell": sname,
                            "category": cat,
                            "element": elem,
                            "is_aoe": int(aoe),
                            "level_band": band_name,
                            "level": lvl,
                            "unlocked_at_lvl": 1,
                            "value": val,
                            "prob_pct": round(prob * 100.0, 2),
                            "htk_vs_myria": 0.0,
                        }
                    )
                continue
            for ci, ch in enumerate(sim.CHARACTERS):
                unlock_lvl = _spell_unlock_level(sp, ci)
                is_unlocked = lvl >= unlock_lvl
                st_arr = tensor[ci, opt_master_idx[ci], 2 if ci == 0 else 0, lvl - 1, :]
                p_st = {
                    "max_hp": int(st_arr[0]),
                    "max_ap": int(st_arr[1]),
                    "power": int(st_arr[2]),
                    "defense": int(st_arr[3]),
                    "agility": int(st_arr[4]),
                    "intelligence": int(st_arr[5]),
                    "crit": int(ch[9]),
                }
                val, prob = _eval_spell_vs_enemy(
                    sp, p_st, e_st, lvl, 1, 0, sim.BOSS_SCALING_TIERED, False, sim
                )
                htk = round(e_st["hp"] / max(1, val), 2) if val > 0 else 0.0
                # Always emit `unblocked`; emit `per_unlocked` only when accessible at this level.
                rows.append(
                    {
                        "mode": "unblocked",
                        "character": ch[0],
                        "spell": sname,
                        "category": cat,
                        "element": elem,
                        "is_aoe": int(aoe),
                        "level_band": band_name,
                        "level": lvl,
                        "unlocked_at_lvl": unlock_lvl,
                        "value": val,
                        "prob_pct": round(prob * 100.0, 2),
                        "htk_vs_myria": htk,
                    }
                )
                if is_unlocked:
                    rows.append(
                        {
                            "mode": "per_unlocked",
                            "character": ch[0],
                            "spell": sname,
                            "category": cat,
                            "element": elem,
                            "is_aoe": int(aoe),
                            "level_band": band_name,
                            "level": lvl,
                            "unlocked_at_lvl": unlock_lvl,
                            "value": val,
                            "prob_pct": round(prob * 100.0, 2),
                            "htk_vs_myria": htk,
                        }
                    )
    return pl.DataFrame(rows)


def _check_fairness_guardrails(
    sim: Any,
    full_df: pl.DataFrame | None,
    mech_stats: dict[str, float] | None,
    scripted_mutations: int,
    boss_death_leaks: int,
    edge_summary: dict[int, dict[str, float]],
) -> list[tuple[str, bool, str]]:
    checks: list[tuple[str, bool, str]] = []
    c0 = sim.CURVE_PROFILES[0]
    classic_native = (
        c0.party_edge == 4
        and c0.player_growth_pct == 100
        and c0.weakness_mult == 1.0
        and c0.formation_synergy_pct == 0
        and c0.resistance_pen_pct == 0
    )
    checks.append(
        (
            "Classic curve strictly native",
            classic_native,
            f"edge={c0.party_edge}% growth={c0.player_growth_pct}%",
        )
    )
    checks.append(
        ("ScriptedEvent mutations == 0", scripted_mutations == 0, str(scripted_mutations))
    )
    checks.append(("Boss Death leaks == 0", boss_death_leaks == 0, str(boss_death_leaks)))
    if mech_stats is not None:
        du = int(mech_stats["dragon_underflows"])
        lc = int(mech_stats["learn_clamp_violations"])
        checks.append(("Dragon AP underflows == 0", du == 0, str(du)))
        checks.append(("Learn clamp violations == 0", lc == 0, str(lc)))
    bal_edge = edge_summary[1]["enhanced_edge_pct"]
    checks.append(
        ("Balanced (Modern) slight edge (~10%)", 5.0 <= bal_edge <= 15.0, f"{bal_edge:+.2f}%")
    )
    if full_df is not None:
        p_tbl = (
            full_df.filter(pl.col("preset") != "")
            .group_by("preset")
            .agg(
                [
                    pl.col("squishy_ttd").mean().alias("ttd"),
                    pl.col("heal_pct").mean().alias("heal_pct"),
                ]
            )
        )
        pmap = {
            r["preset"]: (float(r["ttd"]), float(r["heal_pct"]))
            for r in p_tbl.iter_rows(named=True)
        }
        min_ttd = min(v[0] for v in pmap.values())
        mod_ttd = pmap["Modern"][0]
        min_heal = min(v[1] for v in pmap.values())
        checks.append(("Squishy TTD >= 2.2 (all presets)", min_ttd >= 2.2, f"min={min_ttd:.2f}"))
        checks.append(("Modern Squishy TTD >= 4.0", mod_ttd >= 4.0, f"{mod_ttd:.2f}"))
        checks.append(("Heal% >= 50% (all presets)", min_heal >= 50.0, f"min={min_heal:.1f}%"))
    for label, ok, val in checks:
        assert ok, f"Fairness guardrail FAILED: {label} ({val})"
    return checks


def _write_enhanced_edge_svg(
    out_path: Path,
    sim: Any,
    edge_summary: dict[int, dict[str, float]],
    dt_df: pl.DataFrame,
) -> None:
    width, height = 1120, 480
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">',
        '<rect width="100%" height="100%" fill="#0f172a"/>',
        '<text x="32" y="38" fill="#f8fafc" font-family="ui-sans-serif,system-ui,sans-serif" font-size="20" font-weight="700">BOF3 Enhanced Balance Edge % and 22-Tier Dragon Trial Sweep (-5..+16)</text>',
        '<text x="32" y="58" fill="#94a3b8" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">Relative to Classic native baseline across 210 P(7,3) permutations x 6 formations x 73 enemies (Lv 50)</text>',
    ]
    # Left panel: Enhanced Balance Edge % per curve
    p1x, p1y, p1w, p1h = 40, 82, 500, 360
    parts.append(
        f'<rect x="{p1x}" y="{p1y}" width="{p1w}" height="{p1h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p1x + 16}" y="{p1y + 28}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">Enhanced Balance Edge % vs Classic</text>'
    )
    zero_x = p1x + 210
    max_abs = max(10.0, max(abs(edge_summary[i]["enhanced_edge_pct"]) for i in range(9)))
    parts.append(
        f'<line x1="{zero_x}" y1="{p1y + 44}" x2="{zero_x}" y2="{p1y + p1h - 24}" stroke="#64748b"/>'
    )
    for cid, cname in enumerate(sim.CURVE_NAMES):
        ry = p1y + 52 + cid * 32
        ev = edge_summary[cid]["enhanced_edge_pct"]
        bw = (abs(ev) / max_abs) * 190.0
        bx = zero_x if ev >= 0 else zero_x - bw
        color = "#34d399" if ev >= 0 else "#f87171"
        if cid == 0:
            color = "#94a3b8"
        parts.append(
            f'<text x="{p1x + 124}" y="{ry + 14}" text-anchor="end" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="11">{cname}</text>'
        )
        parts.append(
            f'<rect x="{bx:.1f}" y="{ry}" width="{max(2.0, bw):.1f}" height="18" rx="3" fill="{color}"/>'
        )
        tx = (bx + bw + 6) if ev >= 0 else (bx - 6)
        anchor = "start" if ev >= 0 else "end"
        parts.append(
            f'<text x="{tx:.1f}" y="{ry + 13}" text-anchor="{anchor}" fill="#f8fafc" font-family="ui-monospace,monospace" font-size="10">{ev:+.1f}%</text>'
        )

    # Right panel: 22-tier Dragon Trial HTK curves (Classic, Balanced, Tactical, Overdrive)
    p2x, p2y, p2w, p2h = 564, 82, 516, 360
    parts.append(
        f'<rect x="{p2x}" y="{p2y}" width="{p2w}" height="{p2h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p2x + 16}" y="{p2y + 28}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">Enhanced Mean HTK Across DT -5..+16</text>'
    )
    gx, gy, gw, gh = p2x + 48, p2y + 48, p2w - 72, p2h - 92
    sub_dt = dt_df.filter(pl.col("mode") == "enhanced")
    max_htk = max(5.0, float(sub_dt["mean_htk"].max()))
    palette = (
        ("Classic", "#94a3b8"),
        ("Balanced", "#38bdf8"),
        ("Dynamic", "#34d399"),
        ("Tactical", "#fbbf24"),
        ("Overdrive", "#c084fc"),
    )
    parts.append(f'<line x1="{gx}" y1="{gy + gh}" x2="{gx + gw}" y2="{gy + gh}" stroke="#475569"/>')
    parts.append(f'<line x1="{gx}" y1="{gy}" x2="{gx}" y2="{gy + gh}" stroke="#475569"/>')
    for cname, col in palette:
        cdf = sub_dt.filter(pl.col("curve") == cname).sort("world_tier")
        pts = []
        for r in cdf.iter_rows(named=True):
            px = gx + ((int(r["world_tier"]) + 5) / 21.0) * gw
            py = gy + gh - (float(r["mean_htk"]) / max_htk) * gh
            pts.append(f"{px:.1f},{py:.1f}")
        parts.append(
            f'<polyline fill="none" stroke="{col}" stroke-width="2.2" points="{" ".join(pts)}"/>'
        )
    parts.append(
        f'<text x="{gx}" y="{gy + gh + 18}" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="10">DT -5</text>'
    )
    parts.append(
        f'<text x="{gx + gw * (5.0 / 21.0):.1f}" y="{gy + gh + 18}" text-anchor="middle" fill="#cbd5e1" font-family="ui-monospace,monospace" font-size="10">DT 0</text>'
    )
    parts.append(
        f'<text x="{gx + gw}" y="{gy + gh + 18}" text-anchor="end" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="10">DT +16 (max {max_htk:.1f})</text>'
    )
    parts.append("</svg>")
    svg_text = "\n".join(parts) + "\n"
    ET.fromstring(svg_text)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(svg_text, encoding="utf-8")


def _dragon_tier_label(wt: int) -> str:
    romans = (
        "",
        "I",
        "II",
        "III",
        "IV",
        "V",
        "VI",
        "VII",
        "VIII",
        "IX",
        "X",
        "XI",
        "XII",
        "XIII",
        "XIV",
        "XV",
        "XVI",
    )
    if wt < 0:
        return f"Whelp {romans[-wt]}"
    if wt == 0:
        return "Standard"
    if wt <= 6:
        return f"Wyvern {romans[wt]}"
    if wt <= 12:
        return f"Brood {romans[wt]}"
    return f"Kaiser {romans[wt]}"


def _dragon_tier_level_band(wt: int) -> str:
    if wt <= -3:
        return "Lv 1-20"
    if wt < 0:
        return "Lv 10-35"
    if wt == 0:
        return "Lv 1-99"
    if wt <= 4:
        return "Lv 30-70"
    if wt <= 8:
        return "Lv 50-99"
    if wt <= 12:
        return "Lv 80-150"
    return "Lv 120-255"


def _append_enhanced_edge_section(
    report_path: Path,
    sim: Any,
    edge_summary: dict[int, dict[str, float]],
    guardrails: list[tuple[str, bool, str]],
    dt_df: pl.DataFrame,
    spell_uv_rows: int,
    enh_rows: int,
    dt_rows: int,
) -> None:
    lines = [
        "",
        "## Full-Dimensional Enhanced Balance Edge (255 Levels x 18 Masters x 8 Dragons)",
        "",
        "- Enhanced stat tensor: `7 chars x 18 Master builds x 8 Dragon Forms x 255 levels = 257,040` vectors",
        f"- Enhanced permutation/formation/DT matrix rows: **{enh_rows:,}** (`210 P(7,3) x 6 formations x 9 curves x 22 DT tiers`)",
        f"- Dragon Trial 22-tier sweep rows (`-5..+16`): **{dt_rows:,}**",
        f"- Spells `per_unlocked` vs `unblocked` rows: **{spell_uv_rows:,}** (all {len(PLAYER_SPELLS) + len(ENEMY_SPELLS)} spells)",
        "",
        "| Curve | Baseline HTK | Enhanced HTK | Enhanced TTD | Baseline Edge% | Enhanced Balance Edge% | Build Uplift% |",
        "| :--- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for cid, cname in enumerate(sim.CURVE_NAMES):
        s = edge_summary[cid]
        lines.append(
            f"| {cname} | {s['baseline_htk']:.2f} | {s['enhanced_htk']:.2f} | {s['enhanced_ttd']:.2f} | "
            f"{s['baseline_edge_pct']:+.2f}% | {s['enhanced_edge_pct']:+.2f}% | {s['build_uplift_pct']:+.1f}% |"
        )

    lines += [
        "",
        "## Per-Dragon-Tier Sweet-Spot Table (`DT -5` Whelp V through `+16` Kaiser XVI)",
        "",
        "| DT | Name | Best-Fit Curve | Rec. Level | Sweet-Spot | Mean HTK | Squishy TTD | Heal% | Enhanced Edge% | Pack | Reward Mult | Fairness |",
        "| ---: | :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :--- |",
    ]
    enh_dt = dt_df.filter(pl.col("mode") == "enhanced")
    for wt in range(sim.WORLD_TIER_MIN, sim.WORLD_TIER_MAX + 1):
        prof_wt = sim.eval_world_tier_profile(wt, 50, 255)
        sub = enh_dt.filter(pl.col("world_tier") == wt)
        best_score = -1.0
        best_row: dict[str, Any] | None = None
        best_heal = 75.0
        for r in sub.iter_rows(named=True):
            cname = str(r["curve"])
            cid = sim.CURVE_NAMES.index(cname)
            htk_v = float(r["mean_htk"])
            ttd_v = float(r["mean_squishy_ttd"])
            cprof = sim.CURVE_PROFILES[cid]
            _, dt_h, _, _ = sim.eval_dt_coupling(wt, cid)
            heal_v = round(min(130.0, (58.0 + cprof.heal_cap * 0.45) * dt_h), 1)
            # Score balances crisp pacing (HTK near 4-10), survivability (TTD >= 3.0), and Heal%.
            target_htk = 4.5 + max(0, wt) * 0.35
            htk_s = max(0.0, 100.0 - abs(htk_v - target_htk) * 5.0)
            ttd_s = min(100.0, max(0.0, (ttd_v - 1.0) * 18.0))
            heal_s = min(100.0, max(0.0, 100.0 - abs(heal_v - 85.0) * 1.4))
            score = 0.45 * htk_s + 0.35 * ttd_s + 0.20 * heal_s
            if score > best_score:
                best_score = score
                best_row = r
                best_heal = heal_v
        assert best_row is not None
        ttd_b = float(best_row["mean_squishy_ttd"])
        fair = "PASS" if ttd_b >= 2.2 and best_heal >= 50.0 else "WARN"
        pack_sz = max(1, 3 + int(prof_wt["pack_delta"]))
        rew_m = (float(prof_wt["exp"]) + float(prof_wt["zenny"])) * 0.5
        lines.append(
            f"| {wt:+d} | {_dragon_tier_label(wt)} | {best_row['curve']} | {_dragon_tier_level_band(wt)} | "
            f"{best_score:.2f} | {float(best_row['mean_htk']):.2f} | {ttd_b:.2f} | {best_heal:.1f}% | "
            f"{float(best_row['edge_vs_classic_pct']):+.1f}% | {pack_sz} | {rew_m:.2f}x | {fair} |"
        )

    lines += [
        "",
        "## Fairness Guardrails: PASS",
        "",
        "| Check | Status | Measured |",
        "| :--- | :--- | :--- |",
    ]
    for label, ok, val in guardrails:
        lines.append(f"| {label} | {'PASS' if ok else 'FAIL'} | `{val}` |")
    lines += [
        "",
        "![Enhanced Balance Edge and Dragon Trial Sweep](../assets/sim_enhanced_edge_and_dt.svg)",
        "",
    ]
    existing = report_path.read_text(encoding="utf-8") if report_path.exists() else ""
    report_path.write_text(existing.rstrip() + "\n" + "\n".join(lines), encoding="utf-8")


def run_full_catalog_simulation(
    root: Path,
    sim: Any,
    full_df: pl.DataFrame | None = None,
    mech_stats: dict[str, float] | None = None,
) -> dict[str, Any]:
    pve_df, scripted_mutations, boss_death_leaks = _build_pve_matrix(sim)

    # 2. All 56 Spells (49 player + 7 enemy) across representative tier bosses + all 9 curves.
    rep_enemies = (
        FULL_ENEMIES[4],  # Orc (Normal)
        FULL_ENEMIES[24],  # Dodai (Scripted)
        FULL_ENEMIES[35],  # Contest Garr (MiniBoss)
        FULL_ENEMIES[66],  # Myria (MajorBoss)
        FULL_ENEMIES[70],  # Drak (SuperBoss)
        FULL_ENEMIES[72],  # Mage Lord (SuperBoss)
    )
    spell_rows: list[dict[str, Any]] = []
    for sp in PLAYER_SPELLS + ENEMY_SPELLS:
        sname, side, cat, _base, elem, aoe, _drg, _gc, _em = sp
        for en in rep_enemies:
            for cid in range(len(sim.CURVE_NAMES)):
                caster = (
                    sim.CHARACTERS[1]
                    if cat in ("magic", "heal", "status", "buff", "debuff")
                    else sim.CHARACTERS[0]
                )
                p_st = sim.build_party_stats(caster, "None", "Human", 50)
                e_st = sim.scale_enemy(en, 50, cid, 0, sim.BOSS_SCALING_TIERED, False)
                val, prob = _eval_spell_vs_enemy(
                    sp, p_st, e_st, 50, cid, 0, sim.BOSS_SCALING_TIERED, False, sim
                )
                assert np.isfinite(val) and np.isfinite(prob)
                if cat != "death":
                    assert 1 <= val <= 32767 or val == 0
                spell_rows.append(
                    {
                        "spell": sname,
                        "side": side,
                        "category": cat,
                        "element": elem,
                        "is_aoe": int(aoe),
                        "enemy": en[0],
                        "tier": sim.TIER_NAMES[en[1]],
                        "curve": sim.CURVE_NAMES[cid],
                        "value": val,
                        "prob_pct": round(prob * 100.0, 2),
                        "htk_vs_target": round(e_st["hp"] / max(1, val), 2)
                        if side == "player" and val > 0
                        else 0.0,
                    }
                )

    # 3. Vectorized 73 enemies x 6 presets (using P(7,3)=210 x 6 formations aggregate DPR/TTD).
    perms = np.array(list(itertools.permutations(range(7), 3)), dtype=np.int64)
    p7 = sim.build_party_tensor(50)
    party_pwr_mean = float(np.mean(p7["power"][perms]))
    party_hp_mean = float(np.mean(p7["max_hp"][perms]))
    party_def_mean = float(np.mean(p7["defense"][perms]))
    all_en_rows: list[dict[str, Any]] = []
    for en in FULL_ENEMIES:
        for preset in sim.SCALING_PRESETS:
            e_st = sim.scale_enemy(
                en, 50, int(preset.curve), preset.world_tier, preset.boss_mode, False
            )
            dpr = max(1.0, party_pwr_mean - e_st["def"]) * 3.0
            e_inc = max(1.0, e_st["pwr"] - (party_def_mean * 0.75))
            all_en_rows.append(
                {
                    "enemy": en[0],
                    "tier": sim.TIER_NAMES[en[1]],
                    "preset": preset.name,
                    "curve": sim.CURVE_NAMES[int(preset.curve)],
                    "world_tier": preset.world_tier,
                    "e_hp": e_st["hp"],
                    "e_pwr": e_st["pwr"],
                    "e_def": e_st["def"],
                    "e_int": e_st["int"],
                    "squad_htk": round(e_st["hp"] / dpr, 2),
                    "party_ttd": round(party_hp_mean / e_inc, 2),
                }
            )

    spell_df = pl.DataFrame(spell_rows)
    all_en_df = pl.DataFrame(all_en_rows)
    spell_summary_df = (
        spell_df.group_by(["spell", "side", "category", "element", "is_aoe"])
        .agg(
            [
                pl.col("value").mean().round(1).alias("mean_value"),
                pl.col("value").max().alias("max_value"),
                pl.col("prob_pct").mean().round(1).alias("mean_prob_pct"),
                pl.col("htk_vs_target").mean().round(2).alias("mean_htk"),
            ]
        )
        .sort(["side", "category", "mean_value"], descending=[False, False, True])
    )

    sim_dir = root / "docs" / "simulations"
    all_en_df.write_csv(sim_dir / "py_party_vs_all_enemies_spells.csv")
    spell_summary_df.write_csv(sim_dir / "py_spell_matrix_summary.csv")
    pve_df.write_csv(sim_dir / "py_player_vs_enemy_stats.csv")

    tensor, opt_master_idx, _m_names = _build_enhanced_stat_tensor(sim)
    enh_df, dt_df, edge_summary = _eval_full_enhanced_and_dt(sim, tensor, opt_master_idx)
    spell_uv_df = _eval_spells_unlocked_vs_unblocked(sim, tensor, opt_master_idx)
    guardrails = _check_fairness_guardrails(
        sim, full_df, mech_stats, scripted_mutations, boss_death_leaks, edge_summary
    )
    enh_df.write_csv(sim_dir / "py_full_enhanced_matrix.csv")
    dt_df.write_csv(sim_dir / "py_dragon_tier_sweep.csv")
    spell_uv_df.write_csv(sim_dir / "py_spell_unlocked_vs_unblocked.csv")
    _write_enhanced_edge_svg(
        root / "docs" / "assets" / "sim_enhanced_edge_and_dt.svg", sim, edge_summary, dt_df
    )
    _append_enhanced_edge_section(
        sim_dir / "py_preset_sweet_spots.md",
        sim,
        edge_summary,
        guardrails,
        dt_df,
        len(spell_uv_df),
        len(enh_df),
        len(dt_df),
    )

    _write_spells_vs_bosses_svg(
        root / "docs" / "assets" / "sim_spells_players_vs_bosses.svg", spell_summary_df, all_en_df
    )
    _append_catalog_report(
        sim_dir / "py_mechanics_report.md", spell_summary_df, all_en_df, len(pve_df)
    )
    return {
        "full_enemies": len(FULL_ENEMIES),
        "total_spells": len(PLAYER_SPELLS) + len(ENEMY_SPELLS),
        "pve_rows": len(pve_df),
        "spell_rows": len(spell_df),
        "all_en_rows": len(all_en_df),
        "enh_rows": len(enh_df),
        "dt_rows": len(dt_df),
        "spell_uv_rows": len(spell_uv_df),
        "scripted_mutations": scripted_mutations,
        "boss_death_leaks": boss_death_leaks,
        "edge_summary": edge_summary,
        "guardrails_ok": all(g[1] for g in guardrails),
    }


def _write_spells_vs_bosses_svg(
    out_path: Path, spell_summary_df: pl.DataFrame, all_en_df: pl.DataFrame
) -> None:
    width, height = 1120, 600
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}">',
        '<rect width="100%" height="100%" fill="#0f172a"/>',
        f'<text x="32" y="38" fill="#f8fafc" font-family="ui-sans-serif,system-ui,sans-serif" font-size="20" font-weight="700">BOF3 Full Catalog: {len(PLAYER_SPELLS) + len(ENEMY_SPELLS)} Spells and {len(FULL_ENEMIES)} Enemies / Bosses</text>',
        '<text x="32" y="58" fill="#94a3b8" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12">Top offensive player spells vs Super-Boss and Major-Boss HTK across 6 curated scaling presets</text>',
    ]

    # Left panel: top 10 offensive player spells
    p1x, p1y, p1w, p1h = 40, 86, 510, 480
    parts.append(
        f'<rect x="{p1x}" y="{p1y}" width="{p1w}" height="{p1h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p1x + 16}" y="{p1y + 28}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">Top 12 Player Offensive Spells (Mean Value)</text>'
    )
    top_sp = (
        spell_summary_df.filter(
            (pl.col("side") == "player")
            & pl.col("category").is_in(["magic", "phys", "breath", "dragon"])
        )
        .sort("mean_value", descending=True)
        .head(12)
    )
    max_v = max(1.0, float(top_sp["mean_value"].max()))
    for i, r in enumerate(top_sp.iter_rows(named=True)):
        ry = p1y + 48 + i * 34
        bw = (float(r["mean_value"]) / max_v) * 290.0
        parts.append(
            f'<text x="{p1x + 132}" y="{ry + 15}" text-anchor="end" fill="#cbd5e1" font-family="ui-sans-serif,system-ui,sans-serif" font-size="11">{r["spell"]}</text>'
        )
        parts.append(
            f'<rect x="{p1x + 140}" y="{ry}" width="{bw:.1f}" height="20" rx="3" fill="#38bdf8"/>'
        )
        parts.append(
            f'<text x="{p1x + 146 + bw:.1f}" y="{ry + 14}" fill="#f8fafc" font-family="ui-monospace,monospace" font-size="10.5">{r["mean_value"]:.0f}</text>'
        )

    # Right panel: Mean squad HTK by encounter tier x 6 presets
    p2x, p2y, p2w, p2h = 574, 86, 506, 480
    parts.append(
        f'<rect x="{p2x}" y="{p2y}" width="{p2w}" height="{p2h}" rx="8" fill="#1e293b" stroke="#334155"/>'
    )
    parts.append(
        f'<text x="{p2x + 16}" y="{p2y + 28}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="14" font-weight="600">Mean Squad HTK by Tier (All 73 Enemies)</text>'
    )
    tier_tbl = all_en_df.group_by(["tier", "preset"]).agg(pl.col("squad_htk").mean().alias("htk"))
    tmap = {(r["tier"], r["preset"]): float(r["htk"]) for r in tier_tbl.iter_rows(named=True)}
    tiers = ("Normal", "ScriptedEvent", "MiniBoss", "MajorBoss", "SuperBoss")
    presets = ("Classic", "Modern", "Challenge++", "Tactical", "Hardcore", "Overdrive")
    colors = ("#7c8ba1", "#38bdf8", "#34d399", "#fbbf24", "#f87171", "#c084fc")
    for ti, tname in enumerate(tiers):
        ty = p2y + 56 + ti * 80
        parts.append(
            f'<text x="{p2x + 16}" y="{ty}" fill="#e2e8f0" font-family="ui-sans-serif,system-ui,sans-serif" font-size="12" font-weight="600">{tname}</text>'
        )
        for pi, pname in enumerate(presets):
            hv = tmap.get((tname, pname), 0.0)
            bw = min(360.0, hv * 12.0)
            by = ty + 8 + pi * 9
            parts.append(
                f'<rect x="{p2x + 92}" y="{by}" width="{bw:.1f}" height="7" rx="2" fill="{colors[pi]}"/>'
            )
            parts.append(
                f'<text x="{p2x + 98 + bw:.1f}" y="{by + 7}" fill="#94a3b8" font-family="ui-monospace,monospace" font-size="8">{pname[:4]} {hv:.1f}</text>'
            )

    parts.append("</svg>")
    svg_text = "\n".join(parts) + "\n"
    ET.fromstring(svg_text)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(svg_text, encoding="utf-8")


def _append_catalog_report(
    report_path: Path, spell_summary_df: pl.DataFrame, all_en_df: pl.DataFrame, pve_rows: int
) -> None:
    lines = [
        "",
        f"## Full Catalog: {len(FULL_ENEMIES)} Enemies / Bosses and {len(PLAYER_SPELLS) + len(ENEMY_SPELLS)} Spells",
        "",
        f"- Canonical enemies simulated: **{len(FULL_ENEMIES)}** (23 Normal, 7 ScriptedEvent, 24 MiniBoss, 13 MajorBoss, 6 SuperBoss)",
        f"- Total spells simulated: **{len(PLAYER_SPELLS) + len(ENEMY_SPELLS)}** ({len(PLAYER_SPELLS)} player, {len(ENEMY_SPELLS)} enemy/boss)",
        f"- Player vs enemy stat rows: **{pve_rows:,}**",
        "- Invariants: `0` ScriptedEvent mutations, `0` Boss Death leaks, `0` NaN/Inf values",
        "",
        "### Top 10 Player Spells (Mean Across Tiers and Curves)",
        "",
        "| Spell | Category | Element | Mean Value | Mean Prob% |",
        "| :--- | :--- | :--- | ---: | ---: |",
    ]
    for r in (
        spell_summary_df.filter(pl.col("side") == "player")
        .sort("mean_value", descending=True)
        .head(10)
        .iter_rows(named=True)
    ):
        lines.append(
            f"| {r['spell']} | {r['category']} | {r['element']} | {r['mean_value']:.1f} | {r['mean_prob_pct']:.1f}% |"
        )

    lines += [
        "",
        "### Mean Squad HTK by Tier Across All 6 Presets",
        "",
        "| Tier | Classic | Modern | Challenge++ | Tactical | Hardcore | Overdrive |",
        "| :--- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    tmap = {
        (r["tier"], r["preset"]): float(r["htk"])
        for r in all_en_df.group_by(["tier", "preset"])
        .agg(pl.col("squad_htk").mean().alias("htk"))
        .iter_rows(named=True)
    }
    for tname in ("Normal", "ScriptedEvent", "MiniBoss", "MajorBoss", "SuperBoss"):
        vals = [
            f"{tmap.get((tname, p), 0.0):.2f}"
            for p in ("Classic", "Modern", "Challenge++", "Tactical", "Hardcore", "Overdrive")
        ]
        lines.append(f"| {tname} | " + " | ".join(vals) + " |")

    lines += [
        "",
        "![Full Spells and Bosses Matrix](../assets/sim_spells_players_vs_bosses.svg)",
        "",
    ]
    existing = report_path.read_text(encoding="utf-8") if report_path.exists() else ""
    report_path.write_text(existing.rstrip() + "\n" + "\n".join(lines), encoding="utf-8")
