#include <doctest.h>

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

TEST_CASE("psx_test: console, arena, snapshot, audio, disc, and psyq")
{
    CHECK(psx::test::RunConsoleTest() == 0);
    CHECK(psx::test::RunArenaTest() == 0);
    CHECK(psx::test::RunSnapshotTest() == 0);
    CHECK(psx::test::RunAudioTest() == 0);
    CHECK(psx::test::RunDiscTest() == 0);
#ifdef TEST_HAS_PSYZ
    CHECK(psx::test::RunAudioCdVsyncTest() == 0);
    CHECK(psx::test::RunMemcardTest() == 0);
#endif
}
