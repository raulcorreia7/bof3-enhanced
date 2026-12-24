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

template <int (*Fn)()> int Run(int /*argc*/, char** /*argv*/)
{
    return Fn();
}

const test_suite::Entry kCharacterGrowth{"character_growth_test", Run<RunCharacterGrowthTest>};
const test_suite::Entry kDataTables{"data_tables_test", Run<RunDataTablesTest>};
const test_suite::Entry kDragonGene{"dragon_gene_test", Run<RunDragonGeneTest>};
const test_suite::Entry kRetailMechanics{"retail_mechanics_test", Run<RunRetailMechanicsTest>};
const test_suite::Entry kCalc{"calc_test", Run<RunCalcTest>};

} // namespace
