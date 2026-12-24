#include "config_loader.h"
#include "model.h"
#include "report_writer.h"
#include "sweep_runner.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{

void PrintUsage()
{
    std::cout
        << "Usage: bof3-balance-sim [options]\n"
        << "  --config <path>      TOML config path (default: tools/balance_sim/config.toml)\n"
        << "  --out <dir>          Output directory (default: build/balance-sim)\n"
        << "  --threads <n>        Worker threads (default: hardware_concurrency)\n"
        << "  --preset <name>      Filter preset rows\n"
        << "  --domain <name>      all|curves|dragons|spells|masters|party|enemies|sweetspot\n"
        << "  --format <list>      Comma-separated: json,csv,md\n"
        << "  --compare <a,b>      Include preset comparison section\n"
        << "  --quiet              Suppress summary output\n"
        << "  --help               Show this help\n";
}

bool ParseArgs(int argc, char** argv, balance_sim::CliOptions& opts, std::string& error)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        auto next = [&]() -> const char*
        {
            if (i + 1 >= argc)
            {
                error = "missing value for " + arg;
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h")
        {
            opts.show_help = true;
            return true;
        }
        if (arg == "--quiet")
        {
            opts.quiet = true;
        }
        else if (arg == "--config")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.config_path = v;
        }
        else if (arg == "--out")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.out_dir = v;
        }
        else if (arg == "--threads")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.threads = std::atoi(v);
        }
        else if (arg == "--preset")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.preset_filter = v;
        }
        else if (arg == "--domain")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.domain = v;
        }
        else if (arg == "--format")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.formats = v;
        }
        else if (arg == "--compare")
        {
            const char* v = next();
            if (v == nullptr)
            {
                return false;
            }
            opts.compare_pair = v;
        }
        else
        {
            error = "unknown option: " + arg;
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    balance_sim::CliOptions opts;
    std::string error;
    if (!ParseArgs(argc, argv, opts, error))
    {
        std::cerr << "bof3-balance-sim: " << error << '\n';
        return 2;
    }
    if (opts.show_help)
    {
        PrintUsage();
        return 0;
    }
    balance_sim::BalanceConfig config;
    if (!balance_sim::LoadBalanceConfig(opts.config_path, config, error))
    {
        std::cerr << "bof3-balance-sim: " << error << '\n';
        return 1;
    }
    const balance_sim::SweepResults results = balance_sim::RunBalanceSweep(config, opts);
    if (!balance_sim::WriteSweepReports(results, opts, error))
    {
        std::cerr << "bof3-balance-sim: " << error << '\n';
        return 1;
    }
    if (!opts.quiet)
    {
        std::cout << "bof3-balance-sim: permutations=" << results.permutations
                  << " elapsed_ms=" << results.elapsed_ms << " threads=" << results.threads_used
                  << " guardrails=" << (results.all_guardrails_pass ? "PASS" : "FAIL")
                  << " out=" << opts.out_dir << '\n';
    }
    return 0;
}
