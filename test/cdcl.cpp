#include "aig_dpll_solver.hpp"
#include "aiger_reader.hpp"
#include <catch.hpp>
#include <sstream>

namespace cirsat {

TEST_CASE( "An AND with a constant input cannot override that constant", "[solver]" )
{
    std::istringstream input( "aig 2 1 0 1 1\n4\n\x02\x02" );
    aig_ntk network;
    aiger_reader<aig_ntk> reader( network );
    REQUIRE( lorina::read_aiger( input, reader ) == lorina::return_code::success );

    const auto result = solve_aig( network );
    CHECK_FALSE( result.first );
    CHECK_FALSE( result.second.has_value() );
}

TEST_CASE( "All primary outputs must hold under one input assignment", "[solver]" )
{
    aig_ntk network;
    network.set_num_pis( 1 );
    network.set_num_pos( 2 );
    network.set_num_gates( 0 );
    network.add_gate( gate( 0 ) );
    network.create_pi();
    const auto pi = network.get_gates().at( 1 );
    network.create_po( pi );

    SECTION( "Repeated outputs share the same assignment" )
    {
        network.create_po( pi );
        const auto result = solve_aig( network );
        REQUIRE( result.first );
        REQUIRE( result.second.has_value() );
        REQUIRE( result.second->size() == 1 );
        CHECK( result.second->at( 0 ) );
    }

    SECTION( "Opposite outputs are inconsistent" )
    {
        network.create_po( !pi );
        const auto result = solve_aig( network );
        CHECK_FALSE( result.first );
        CHECK_FALSE( result.second.has_value() );
    }
}

TEST_CASE( "The default solver follows the majority vote on the frontier", "[solver]" )
{
    aig_ntk network;
    network.set_num_pis( 4 );
    network.set_num_pos( 3 );
    network.set_num_gates( 3 );
    network.add_gate( gate( 0 ) );
    for ( int i = 0; i < 4; ++i )
        network.create_pi();

    // All three ANDs must be false. The first favors x = 0, the other two favor x = 1.
    const auto x = network.get_gates().at( 1 );
    for ( unsigned i = 2; i <= 4; ++i )
    {
        network.create_and( i == 2 ? x : !x, network.get_gates().at( i ) );
        network.create_po( !network.get_gates().back() );
    }

    const auto result = solve_aig( network );
    REQUIRE( result.first );
    REQUIRE( result.second.has_value() );
    REQUIRE( result.second->size() == 4 );
    CHECK( result.second->at( 0 ) );
    CHECK_FALSE( result.second->at( 1 ) );
}

TEST_CASE( "Glue restarts respect the minimum interval and the root level", "[solver]" )
{
    GlueRestartSchedule schedule;
    for ( int i = 0; i < 99; ++i )
    {
        schedule.observe( i < 50 ? 1 : 5 );
        REQUIRE_FALSE( schedule.due( 1 ) );
    }
    schedule.observe( 5 );
    CHECK_FALSE( schedule.due( 0 ) );
    CHECK( schedule.due( 1 ) );
    CHECK_FALSE( schedule.due( 1 ) );
}

} // namespace cirsat
