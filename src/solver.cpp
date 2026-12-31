/**
 * @file solver.cpp
 * @brief Implementation of circuit-based SAT solver
 * @copyright Copyright (c) 2023- Zhufei Chu, Ningbo University. MIT License.
 */

#include "solver.hpp"
#include "aig.hpp"
#include "aig_dpll_solver.hpp"
#include "aig_sweeper.hpp"
#include "aiger_reader.hpp"
#include "solver_statistics.hpp"
#include <fstream>
#include <lorina/aiger.hpp>
#include <stdexcept>
#include <string_view>

namespace cirsat {

struct Solver::Impl {
    aig_ntk network;
};

Solver::Solver() : pimpl( new Impl() )
{
}

Solver::~Solver()
{
    delete pimpl;
}

bool Solver::load_aiger( const std::string& filename )
{
    std::ifstream file( filename, std::ios::binary );
    char magic[3];
    if ( !file.read( magic, sizeof( magic ) ) )
        return false;

    file.seekg( 0 );
    scoped_solver_timer timer( timing_phase::aiger_parse );
    // Parse into a fresh network so repeated loads cannot mix two circuits.
    aig_ntk network;
    aiger_reader<aig_ntk> reader( network );
    try
    {
        const auto result = std::string_view( magic, sizeof( magic ) ) == "aag"
                                ? lorina::read_ascii_aiger( file, reader )
                                : lorina::read_aiger( file, reader );
        if ( result != lorina::return_code::success )
            return false;
    }
    catch ( const std::invalid_argument& )
    {
        return false;
    }
    pimpl->network = std::move( network );
    return true;
}

aig_ntk const& Solver::network() const
{
    return pimpl->network;
}

std::pair<bool, std::optional<std::vector<bool>>> Solver::solve()
{
    return solve( false );
}

std::pair<bool, std::optional<std::vector<bool>>> Solver::solve( bool check_frontier )
{
    return solve_aig( pimpl->network, check_frontier );
}

void Solver::sweep()
{
    // Sweeping creates temporary learning gates. Keep the loaded circuit intact.
    auto network = pimpl->network;
    aig_sweep_solver sweeper( network );
    solve_sweep( sweeper, network.get_num_pos() );
}

} // namespace cirsat
