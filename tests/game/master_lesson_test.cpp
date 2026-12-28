#include "games/bof3/descriptor.h"
#include "games/bof3/hooks.h"
#include "games/bof3/qol/hud.h"
#include "master_lesson_fixture.h"
#include "sdk/runtime/gameplay.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <utility>

namespace
{

constexpr std::size_t kMasters = 17;
constexpr std::size_t kLessonRows = 6;
constexpr std::size_t kMygas = 1;
constexpr std::uint8_t kNoAbility = 0xFF;

int s_learned_events = 0;
int s_last_ability = 0;

int CountSkillLearned(int id, std::va_list context)
{
    if (id == MasterFixtureSkillEvent())
    {
        (void)va_arg(context, int);
        s_last_ability = va_arg(context, int);
        ++s_learned_events;
    }
    return 0;
}

void Configure(bool learn_all)
{
    runtime::CheatFrame frame{};
    frame.master_learn_all = learn_all;
    bof3::GameplayServices().apply_cheats(frame);
    bof3::HookSystem::BindSlot(bof3::HookSlot::Observer, nullptr, &CountSkillLearned);
    s_learned_events = 0;
}

void CheckLesson(int index)
{
    MasterFixtureLesson(index);
    CHECK(std::cmp_equal(s_last_ability, kMasterFixtureAbilities[index]));
    CHECK(s_learned_events == index + 1);
}

void CheckLearnAllInOneTalk(int due)
{
    MasterFixtureReset(due);
    Configure(true);
    MasterFixtureStart();
    for (int i = 0; i < due; ++i)
    {
        CheckLesson(i);
    }
    MasterFixtureFinish();
    CHECK(s_learned_events == due);
}

void CheckOneLessonPerTalkWhenOff()
{
    MasterFixtureReset(kMasterFixtureSkills);
    Configure(false);
    for (int i = 0; i < kMasterFixtureSkills; ++i)
    {
        MasterFixtureStart();
        CheckLesson(i);
        MasterFixtureFinish();
    }
}

void CheckRewindMidSequence()
{
    MasterFixtureReset(kMasterFixtureSkills);
    Configure(true);
    MasterFixtureStart();
    CheckLesson(0);
    MasterFixtureSave();
    CheckLesson(1);
    CheckLesson(2);
    MasterFixtureFinish();
    MasterFixtureLoad();
    s_learned_events = 1;
    CheckLesson(1);
    CheckLesson(2);
    MasterFixtureFinish();
}

void CheckAlertOncePerSkill()
{
    Configure(false);
    MasterFixtureReset(kMasterFixtureSkills);
    std::array<std::array<std::array<std::uint8_t, 2>, kLessonRows>, kMasters> rows{};
    for (auto& master : rows)
    {
        for (auto& row : master)
        {
            row = {UINT8_MAX, kNoAbility};
        }
    }
    for (int i = 0; i < kMasterFixtureSkills; ++i)
    {
        rows[kMygas][static_cast<std::size_t>(i)] = {1, kMasterFixtureAbilities[i]};
    }
    CHECK(QolSetMasterLessons(rows[0][0].data(), sizeof(rows)) == 1);
    QolMasterAlert alert{};
    for (int i = 0; i < kMasterFixtureSkills; ++i)
    {
        CHECK(QolPollMasterAlert(&alert) == 1);
    }
    CHECK(QolPollMasterAlert(&alert) == 0);
    QolResetTelemetry();
    MasterFixtureStart();
    CheckLesson(0);
    MasterFixtureFinish();
    for (int i = 1; i < kMasterFixtureSkills; ++i)
    {
        CHECK(QolPollMasterAlert(&alert) == 1);
    }
    CHECK(QolPollMasterAlert(&alert) == 0);
    CHECK(QolSetMasterLessons(rows[0][0].data(), sizeof(rows) - 1U) == 0);
    CHECK(QolPollMasterAlert(&alert) == 0);
}
} // namespace

TEST_CASE("master_lesson_test: learn-all, single-talk, rewind, and alerts")
{
    CheckLearnAllInOneTalk(0);
    CheckLearnAllInOneTalk(1);
    CheckLearnAllInOneTalk(kMasterFixtureSkills);
    CheckOneLessonPerTalkWhenOff();
    CheckRewindMidSequence();
    CheckAlertOncePerSkill();
}
