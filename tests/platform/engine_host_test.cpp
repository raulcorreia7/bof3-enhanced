
namespace engine::test
{
int RunDiskWorkerTest();
int RunSaveCliTest();
#if BOF3_FEATURE_CRASH_RECORDER
int RunFlightRecorderTest();
#endif
}
#ifdef MODDING_ENABLED
namespace modding::v1::test
{
int RunVmTest();
}
#endif

int main()
{
    int rc = 0;
    rc |= engine::test::RunDiskWorkerTest();
    rc |= engine::test::RunSaveCliTest();
#if BOF3_FEATURE_CRASH_RECORDER
    rc |= engine::test::RunFlightRecorderTest();
#endif
#ifdef MODDING_ENABLED
    rc |= modding::v1::test::RunVmTest();
#endif
    return rc == 0 ? 0 : 1;
}
