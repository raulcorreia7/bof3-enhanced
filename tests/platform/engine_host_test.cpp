
namespace engine::test
{
int RunDiskWorkerTest();
int RunSaveCliTest();
int RunFlightRecorderTest();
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
    rc |= engine::test::RunFlightRecorderTest();
#ifdef MODDING_ENABLED
    rc |= modding::v1::test::RunVmTest();
#endif
    return rc == 0 ? 0 : 1;
}
