#include "../suite.h"

namespace psx::test
{
int RunConsoleTest();
int RunArenaTest();
int RunSnapshotTest();
int RunAudioTest();
int RunDiscTest();
#ifdef TEST_HAS_PSYZ
int RunAudioCdVsyncTest();
int RunMemcardTest();
#endif
} // namespace psx::test

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    int rc = 0;
    rc |= psx::test::RunConsoleTest();
    rc |= psx::test::RunArenaTest();
    rc |= psx::test::RunSnapshotTest();
    rc |= psx::test::RunAudioTest();
    rc |= psx::test::RunDiscTest();
#ifdef TEST_HAS_PSYZ
    rc |= psx::test::RunAudioCdVsyncTest();
    rc |= psx::test::RunMemcardTest();
#endif
    return rc == 0 ? 0 : 1;
}

const test_suite::Entry kEntry{"psx_test", RunTest};

} // namespace
