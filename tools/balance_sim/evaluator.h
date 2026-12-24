#pragma once

#include "model.h"

namespace balance_sim
{

StatBlock ComputePlayerStats(const CharacterSpec& character, int level, const MasterSpec& master,
                             const FormSpec& form, int curve, int player_stat_pct,
                             const std::vector<int>& checkpoints);

ScaledEnemy ComputeScaledEnemy(const EnemySpec& enemy, int target_level, int world_tier,
                               int boss_mode, int curve, int enemy_stat_pct, int max_level);

int EvalPlayerPhysicalDamage(const StatBlock& attacker, const ScaledEnemy& enemy, int curve,
                             int formation_id, int slot, int skill_pct, bool is_dragon);

int EvalPlayerSpellDamage(const StatBlock& caster, const ScaledEnemy& enemy, const SpellSpec& spell,
                          int curve, int formation_id, int slot);

int EvalEnemyHitDamage(const ScaledEnemy& enemy, const StatBlock& defender, int curve,
                       int formation_id, int slot, double dmg_taken_mult, int party_edge_pct);

int EvalHealAmount(const StatBlock& healer, int base_heal, int curve, int formation_id, int slot);

int EvalDragonUptimeTurns(const StatBlock& stats, const FormSpec& form, int curve);

double EvalSweetSpotScore(double mean_htk, double target_htk, double squishy_ttd, double min_ttd,
                          double mean_heal_pct, double edge_pct, const TargetBands& bands);

bool CheckFairnessGuardrails(double squishy_ttd, double min_ttd, double mean_heal_pct,
                             int one_dmg_walls, int overflow_count, int dragon_underflows,
                             const TargetBands& bands);

} // namespace balance_sim
