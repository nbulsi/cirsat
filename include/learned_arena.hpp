#pragma once
#include "aig.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace cirsat {

// Watchers and reasons carry base + slot, never a pointer into the literal pool.
// Detaching a clause ends propagation, but its reason may outlive both watches.
class LearnedArena
{
  public:
    struct Slot {
        double score = 0;
        size_t offset = 0;
        uint32_t length = 0;
        uint32_t refs = 0;
        std::array<uint32_t, 2> positions{ 0, 1 };
        bool detached = false;
    };
    struct View {
        const uint32_t* words;
        uint32_t length;
        GateId gate( size_t i ) const
        {
            return words[i] >> 1;
        }
        bool bad( size_t i ) const
        {
            return words[i] & 1u;
        }
    };

  private:
    GateId base;
    std::vector<Slot> slots;
    std::vector<GateId> free_ids;
    std::vector<uint32_t> pool;
    size_t wasted = 0;
    void reclaim( GateId ref )
    {
        auto& s = slot( ref );
        wasted += s.length;
        s.length = 0;
        free_ids.push_back( ref );
    }

  public:
    size_t collections = 0, reused = 0, deferred = 0;
    explicit LearnedArena( size_t gates ) : base( static_cast<GateId>( gates ) )
    {
        if ( gates > ( size_t( 1 ) << 31 ) )
            throw std::length_error( "gate id exceeds packed range" );
    }
    Slot& slot( GateId ref )
    {
        return slots[ref - base];
    }
    const Slot& slot( GateId ref ) const
    {
        return slots[ref - base];
    }
    // A view is valid only until the next allocation or collection.
    View view( GateId ref ) const
    {
        const auto& s = slot( ref );
        return { pool.data() + s.offset, s.length };
    }
    GateId add( const std::vector<GateId>& gates, const std::vector<bool>& values, double score )
    {
        GateId ref;
        if ( free_ids.empty() )
        {
            if ( slots.size() >= INVALID_GATE - base )
                throw std::length_error( "clause id overflow" );
            ref = base + slots.size();
            slots.emplace_back();
        }
        else
        {
            ref = free_ids.back();
            free_ids.pop_back();
            ++reused;
        }
        auto& s = slot( ref );
        s = Slot{};
        s.score = score;
        s.offset = pool.size();
        s.length = static_cast<uint32_t>( gates.size() );
        for ( GateId id : gates )
            pool.push_back( ( id << 1 ) | uint32_t( values[id] ) );
        return ref;
    }
    void pin( GateId ref )
    {
        ++slot( ref ).refs;
    }
    void unpin( GateId ref )
    {
        auto& s = slot( ref );
        if ( !s.refs )
            throw std::logic_error( "unbalanced reason release" );
        if ( !--s.refs && s.detached )
            reclaim( ref );
    }
    void detach( GateId ref )
    {
        auto& s = slot( ref );
        s.detached = true;
        if ( !s.refs )
            reclaim( ref );
        else
            ++deferred;
    }
    // Only called between propagations and after compacting the live-id list.
    // Repack also detached-but-pinned clauses. No watcher or reason needs patching.
    void collect()
    {
        if ( !wasted || wasted < pool.size() / 3 )
            return;
        std::vector<uint32_t> next;
        next.reserve( pool.size() - wasted / 2 );
        for ( auto& s : slots )
        {
            if ( !s.length )
                continue;
            auto first = pool.begin() + s.offset;
            s.offset = next.size();
            next.insert( next.end(), first, first + s.length );
        }
        pool.swap( next );
        wasted = 0;
        ++collections;
    }
    size_t slot_count() const
    {
        return slots.size();
    }
};
} // namespace cirsat
