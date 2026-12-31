#include "aag_parser.h"

#include <istream>
#include <limits>
#include <sstream>
#include <string>

namespace AAG {
bool Parser::parse( std::istream& is, AigGraph& graph )
{
    std::string header;
    if ( !std::getline( is, header ) )
        return false;

    std::istringstream fields( header );
    std::string magic;
    uint32_t variables, inputs, latches, outputs, ands;
    if ( !( fields >> magic >> variables >> inputs >> latches >> outputs >> ands ) || magic != "aag" || latches != 0 ||
         outputs == 0 || ands == 0 || variables > ( std::numeric_limits<uint32_t>::max() >> 1 ) || inputs > variables ||
         ands != variables - inputs )
        return false;

    // The legacy solver uses dense zero-based IDs and has no constant node.
    graph.gates().resize( variables );
    for ( uint32_t i = 0; i < variables; ++i )
        graph.gate( i ).id() = i;

    for ( uint32_t i = 1; i <= inputs; ++i )
    {
        uint32_t lit;
        if ( !( is >> lit ) || lit != 2 * i )
            return false;
        graph.add_input( lit );
    }
    for ( uint32_t i = 0; i < outputs; ++i )
    {
        uint32_t lit;
        if ( !( is >> lit ) || lit < 2 || lit / 2 > variables )
            return false;
        graph.add_output( lit );
    }
    for ( uint32_t i = inputs + 1; i <= variables; ++i )
    {
        uint32_t out, left, right;
        if ( !( is >> out >> left >> right ) || out != 2 * i || left < 2 || right < 2 || left >= out || right >= out )
            return false;
        graph.add_gate( out, left, right );
    }
    return true;
}
} // namespace AAG
