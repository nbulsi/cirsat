#include "cmd_aag.hpp"
#include "aag_parser.h"
#include "aag_solver.h"
#include <charconv>
#include <fstream>
#include <iostream>
#include <string_view>

int run_cmd_aag( int argc, char** argv )
{
    int conflict_limit = 100000000;
    int verbose = 0;
    const char* filename = nullptr;
    for ( int i = 1; i < argc; ++i )
    {
        std::string_view option( argv[i] );
        if ( option == "-h" || option == "--help" )
        {
            std::cout << "Usage: cirsat aag FILE.aag [-C NUM] [-v]\n"
                      << "  -C NUM   Conflict limit (default 100000000)\n"
                      << "  -v       Print the input assignment and statistics\n";
            return 0;
        }
        if ( option == "-v" )
            verbose = 1;
        else if ( option.substr( 0, 2 ) == "-C" )
        {
            auto value = option.substr( 2 );
            if ( value.empty() && i + 1 < argc )
                value = argv[++i];
            const auto end = value.data() + value.size();
            const auto result = std::from_chars( value.data(), end, conflict_limit );
            if ( result.ec != std::errc{} || result.ptr != end || conflict_limit < 0 )
            {
                std::cerr << "Invalid conflict limit for -C\n";
                return 1;
            }
        }
        else if ( !filename && !option.empty() && option.front() != '-' )
            filename = argv[i];
        else
        {
            std::cerr << "Unexpected aag argument: " << option << '\n';
            return 1;
        }
    }
    if ( !filename )
    {
        std::cerr << "No AAG file specified\n";
        return 1;
    }
    std::ifstream file( filename );
    AAG::AigGraph graph;
    AAG::Parser parser;
    if ( !file || !parser.parse( file, graph ) )
    {
        std::cerr << "Cannot open or parse legacy AAG file " << filename << '\n';
        return 1;
    }
    AAG::solver solver( graph );
    solver.run( conflict_limit, verbose );
    return 0;
}
