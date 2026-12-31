#pragma once
#include "aig.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace cirsat {

// Add only once when an AND becomes false with both inputs unassigned.
// Remove stale entries lazily during branching. Reverse swap-and-pop to
// restore the exact pre-decision state, including entries removed by cleaning.
class FrontierTrail
{
    struct Edit {
        GateId removed;
        uint32_t position;
    };
    std::vector<Edit> log;

  public:
    std::vector<GateId> gates;
    size_t mark() const
    {
        return log.size();
    }
    void add( GateId g, int level )
    {
        if ( level )
            log.push_back( { INVALID_GATE, 0 } );
        gates.push_back( g );
    }
    void erase( size_t i, int level )
    {
        if ( level )
            log.push_back( { gates[i], static_cast<uint32_t>( i ) } );
        gates[i] = gates.back();
        gates.pop_back();
    }
    void restore( size_t start )
    {
        while ( log.size() > start )
        {
            Edit e = log.back();
            log.pop_back();
            if ( e.removed == INVALID_GATE )
                gates.pop_back();
            else if ( e.position == gates.size() )
                gates.push_back( e.removed );
            else
            {
                gates.push_back( gates[e.position] );
                gates[e.position] = e.removed;
            }
        }
    }
};

// Restart when the recent mean LBD exceeds the global mean by 25%.
class GlueRestartSchedule
{
    uint64_t since = 0;
    uint64_t total = 0, count = 0, recent = 0;
    std::array<uint32_t, 50> window{};
    size_t cursor = 0, filled = 0;

  public:
    uint64_t lbd_sum() const
    {
        return total;
    }
    uint64_t glue_count = 0;
    void observe( unsigned lbd )
    {
        ++since;
        ++count;
        total += lbd;
        glue_count += lbd <= 2;
        recent -= window[cursor];
        window[cursor] = lbd;
        recent += lbd;
        cursor = ( cursor + 1 ) % window.size();
        if ( filled < window.size() )
            ++filled;
    }
    // Evaluate only after the asserting BCP chain has reached a fixed point.
    bool due( int level )
    {
        if ( !level || since < 100 )
            return false;
        const bool degraded = filled == window.size() && double( recent ) / filled > 1.25 * ( double( total ) / count );
        if ( since < 5000 && !degraded )
            return false;
        since = 0;
        return true;
    }
};
} // namespace cirsat
