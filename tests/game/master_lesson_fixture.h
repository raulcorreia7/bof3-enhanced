#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        kMasterFixtureSkills = 3
    };

    extern const uint8_t kMasterFixtureAbilities[kMasterFixtureSkills];

    void MasterFixtureReset(int due);
    void MasterFixtureStart(void);
    void MasterFixtureLesson(int index);
    void MasterFixtureFinish(void);
    void MasterFixtureSave(void);
    void MasterFixtureLoad(void);
    int MasterFixtureSkillEvent(void);

#ifdef __cplusplus
}
#endif
