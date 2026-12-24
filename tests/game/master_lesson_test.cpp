#include "game/descriptor.h"
#include "game/hooks.h"
#include "game/qol/hud.h"

#include "../suite.h"
#include "master_lesson_fixture.h"
#include "runtime/gameplay.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <utility>

namespace
{

constexpr std::size_t kMasters = 17;
constexpr std::size_t kLessonRows = 6;
constexpr std::size_t kMygas = 1;
constexpr std::uint8_t kNoAbility = 0xFF;

int s_learned_events = 0;
int s_last_ability = 0;

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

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
    Check(std::cmp_equal(s_last_ability, kMasterFixtureAbilities[index]));
    Check(s_learned_events == index + 1);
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
    Check(s_learned_events == due);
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
    Check(QolSetMasterLessons(rows[0][0].data(), sizeof(rows)) == 1);
    QolMasterAlert alert{};
    for (int i = 0; i < kMasterFixtureSkills; ++i)
    {
        Check(QolPollMasterAlert(&alert) == 1);
    }
    Check(QolPollMasterAlert(&alert) == 0);
    QolResetTelemetry();
    MasterFixtureStart();
    CheckLesson(0);
    MasterFixtureFinish();
    for (int i = 1; i < kMasterFixtureSkills; ++i)
    {
        Check(QolPollMasterAlert(&alert) == 1);
    }
    Check(QolPollMasterAlert(&alert) == 0);
    Check(QolSetMasterLessons(rows[0][0].data(), sizeof(rows) - 1U) == 0);
    Check(QolPollMasterAlert(&alert) == 0);
}
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    CheckLearnAllInOneTalk(0);
    CheckLearnAllInOneTalk(1);
    CheckLearnAllInOneTalk(kMasterFixtureSkills);
    CheckOneLessonPerTalkWhenOff();
    CheckRewindMidSequence();
    CheckAlertOncePerSkill();
    return 0;
}

const test_suite::Entry kEntry{"master_lesson_test", RunTest};

} // namespace
