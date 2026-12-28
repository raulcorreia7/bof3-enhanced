#include "../suite.h"

// Registers the C handler tests, which are compiled as C objects with the native bindings ABI.
extern "C"
{
    int RunCharacterGrowthTest(void);
    int RunDataTablesTest(void);
    int RunDragonGeneTest(void);
    int RunRetailMechanicsTest(void);
    int RunCalcTest(void);
}

namespace
{

int RunCHandlerTests(int /*argc*/, char** /*argv*/)
{
    if (const int rc = RunCharacterGrowthTest(); rc != 0)
    {
        return rc;
    }
    if (const int rc = RunDataTablesTest(); rc != 0)
    {
        return rc;
    }
    if (const int rc = RunDragonGeneTest(); rc != 0)
    {
        return rc;
    }
    if (const int rc = RunRetailMechanicsTest(); rc != 0)
    {
        return rc;
    }
    return RunCalcTest();
}

const test_suite::Entry kCHandlerTests{"c_handler_tests", RunCHandlerTests};

} // namespace
