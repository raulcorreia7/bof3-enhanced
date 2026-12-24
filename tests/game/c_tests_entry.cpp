#include "../suite.h"

// Registers the C handler tests, which are compiled as C objects with the native bindings ABI.
extern "C"
{
    int run_character_growth_test(void);
    int run_data_tables_test(void);
    int run_dragon_gene_test(void);
    int run_retail_mechanics_test(void);
    int run_calc_test(void);
}

namespace
{

template <int (*Fn)()> int Run(int /*argc*/, char** /*argv*/)
{
    return Fn();
}

const test_suite::Entry kCharacterGrowth{"character_growth_test", Run<run_character_growth_test>};
const test_suite::Entry kDataTables{"data_tables_test", Run<run_data_tables_test>};
const test_suite::Entry kDragonGene{"dragon_gene_test", Run<run_dragon_gene_test>};
const test_suite::Entry kRetailMechanics{"retail_mechanics_test", Run<run_retail_mechanics_test>};
const test_suite::Entry kCalc{"calc_test", Run<run_calc_test>};

} // namespace
