/**
 * @file cirsat.cpp
 * @brief Main entry for the cirsat SAT solver
 *
 * Copyright (c) 2023- Zhufei Chu, Ningbo University
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "aig.hpp"
#include "cmd_aag.hpp"
#include "mffc_view.hpp"
#include "solver.hpp"
#include "solver_statistics.hpp"

#include <charconv>
#include <chrono>
#include <iostream>
#include <string>
#include <string_view>

static void printUsage()
{
    std::cout << "Usage: cirsat [command] [options]\n"
              << "\nCommands:\n"
              << "  solve <circuit_file>   Require all primary outputs to be true\n"
              << "  aag <file> [-C N] [-v] Solve the first output with the legacy AAG solver\n"
              << "\nOptions:\n"
              << "  -h, --help             Show this help message\n"
              << "  -v, --version          Show version information\n"
              << "\nSolve options:\n"
              << "  -v                     Print total and solve times\n"
              << "  --verbose              Print the assignment and enumerate MFFCs\n"
              << "  --limit <N>            Max nodes traversed when collecting an MFFC (default 100)\n"
              << "  --sweep                Solve each output separately\n"
              << "  --check-frontier       Verify each branch choice (regular solve)\n"
              << "  --bcp-detail           Count propagation scans (regular solve)\n"
              << "  --time, --timing       Show cumulative phase timings in microseconds\n"
              << "  --stats                Print all solver statistics\n"
              << "  --conflicts            Count conflicts\n"
              << "  --decisions            Count branching decisions\n"
              << "  --propagations         Count processed propagation queue entries\n"
              << "  --learned              Count learned gates, excluding unit learns\n"
              << "  --restarts             Count restarts\n";
}

static void printMffcs( const cirsat::aig_ntk& network, uint32_t limit )
{
    const auto& gates = network.get_gates();
    const auto first_internal = static_cast<cirsat::GateId>( network.get_inputs().size() + 1u );
    uint32_t matched = 0u;
    for ( cirsat::GateId root = first_internal; root < gates.size(); ++root )
    {
        cirsat::mffc_view view{ network, root, limit };
        if ( view.empty() )
            continue;

        ++matched;
        std::cout << "[mffc] root=g" << root << " size=" << view.size() << " leaves=" << view.num_pis()
                  << " gates=" << view.num_gates() << "\n";
    }
    std::cout << "[mffc] count=" << matched << "\n";
}

static int runSolve( int argc, char* argv[] )
{
    if ( argc < 3 )
    {
        std::cerr << "Error: No circuit file specified\n";
        return 1;
    }

    bool verbose = false;
    bool show_time = false;
    bool sweep = false;
    bool check_frontier = false;
    uint32_t limit = 100u;
    cirsat::statistics_options statistics;
    for ( int i = 3; i < argc; ++i )
    {
        const std::string option = argv[i];
        if ( option == "--verbose" )
            verbose = true;
        else if ( option == "-v" )
            show_time = true;
        else if ( option == "--sweep" )
            sweep = true;
        else if ( option == "--check-frontier" )
            check_frontier = true;
        else if ( option == "--limit" )
        {
            const std::string_view value( ++i < argc ? argv[i] : "" );
            const auto end = value.data() + value.size();
            const auto result = std::from_chars( value.data(), end, limit );
            if ( result.ec != std::errc{} || result.ptr != end )
            {
                std::cerr << "Expected a nonnegative integer after --limit\n";
                return 2;
            }
        }
        else if ( !statistics.parse( option ) )
        {
            std::cerr << "Unknown solve option: " << option << '\n';
            return 2;
        }
    }
    if ( sweep && ( check_frontier || statistics.bcp_detail ) )
    {
        std::cerr << "--check-frontier and --bcp-detail are only available for regular solve\n";
        return 2;
    }

    if ( verbose )
        std::cout << "Processing circuit file: " << argv[2] << '\n';

    using clock = std::chrono::steady_clock;
    const auto total_start = clock::now();
    cirsat::statistics_report report( statistics );
    cirsat::Solver solver;
    if ( !solver.load_aiger( argv[2] ) )
    {
        std::cerr << "Error: Cannot open or parse file " << argv[2] << '\n';
        return 1;
    }

    const auto solve_start = clock::now();
    clock::time_point solve_end;
    if ( sweep )
    {
        solver.sweep();
        solve_end = clock::now();
    }
    else
    {
        auto [is_sat, solution] = solver.solve( check_frontier );
        solve_end = clock::now();
        std::cout << ( is_sat ? "SAT\n" : "UNSAT\n" );
        if ( verbose && solution )
        {
            std::cout << "Solution:\n";
            for ( size_t i = 0; i < solution->size(); ++i )
                std::cout << "Input " << i << ": " << ( ( *solution )[i] ? "1" : "0" ) << "\n";
        }
    }
    if ( show_time || statistics.timing )
    {
        const auto end = clock::now();
        using std::chrono::duration_cast;
        using std::chrono::microseconds;
        std::cout << "total time: " << duration_cast<microseconds>( end - total_start ).count() << " us\n";
        std::cout << "solve time: " << duration_cast<microseconds>( solve_end - solve_start ).count() << " us\n";
    }
    if ( verbose )
        printMffcs( solver.network(), limit );
    return 0;
}

int main( int argc, char* argv[] )
{
    if ( argc < 2 )
    {
        printUsage();
        return 1;
    }

    const std::string arg = argv[1];
    if ( arg == "-h" || arg == "--help" )
    {
        printUsage();
        return 0;
    }
    if ( arg == "-v" || arg == "--version" )
    {
        std::cout << "cirsat version 1.0.0\n";
        return 0;
    }
    if ( arg == "solve" )
        return runSolve( argc, argv );
    if ( arg == "aag" )
        return run_cmd_aag( argc - 1, argv + 1 );

    std::cerr << "Unknown command: " << arg << '\n';
    printUsage();
    return 1;
}
