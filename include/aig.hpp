#ifndef CIRSAT_AIG_HPP
#define CIRSAT_AIG_HPP

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define NULL_INDEX 0xffffffff

namespace cirsat {

enum class GateType { AND, OR, NOT, NAND, NOR, XOR, XNOR, BUF, MUX, UNKNOWN };

using GateId = uint32_t;
using Direct_ImplicationTable = std::unordered_map<GateId, std::array<std::vector<std::pair<GateId, bool>>, 2>>;
using Indirect_ImplicationTable = std::array<std::vector<std::vector<GateId>>, 2>;
constexpr uint32_t INVALID_GATE = std::numeric_limits<uint32_t>::max();
struct Watch_Values {
    bool input1;
    bool input2;
    bool output;
};

struct Watch_points {
    bool input1;
    bool input2;
    bool output;
};

struct AndWatchData {
    Watch_Values bad_values{};
    Watch_points watched_pins{};
};

// Record watch insertions so a sweep can undo them between outputs.
struct IiPushLog {
    uint8_t val;
    GateId node;
};

struct gate {
    GateType type = GateType::AND;
    std::array<uint8_t, 2u> info{ 0, 0 }; // [0]--number of fanouts; [1]--visited flag
    std::array<GateId, 2u> children{ NULL_INDEX, NULL_INDEX };
    std::vector<GateId> outputs;
    std::vector<GateId> fanins;
    float activity = 0.0f;

    union {
        struct {
            uint32_t complement : 1;
            GateId index : 31;
        };
        uint32_t data;
    };

    gate() = default;

    gate( uint32_t index, uint32_t complement ) : index( index ), complement( complement )
    {
    }

    explicit gate( uint32_t data ) : data( data )
    {
    }

    gate operator!() const
    {
        return gate( data ^ 1 );
    }
    gate operator+() const
    {
        return { index, 0 };
    }
    gate operator-() const
    {
        return { index, 1 };
    }
    gate operator^( bool complement ) const
    {
        return gate( data ^ ( complement ? 1 : 0 ) );
    }
    bool operator==( gate const& other ) const
    {
        return data == other.data;
    }
    bool operator!=( gate const& other ) const
    {
        return data != other.data;
    }
    bool operator<( gate const& other ) const
    {
        return data < other.data;
    }
};

class aig_ntk
{
  public:
    aig_ntk() = default;

    void create_pi()
    {
        const auto index = m_gates.size();
        m_gates.emplace_back( index, 0 );
        auto& node = m_gates.back();
        node.children[0] = node.children[1] = index;
        m_inputs.push_back( index );
    }

    void create_po( const gate& s )
    {
        m_gates[s.index].info[0]++;
        m_outputs.push_back( s.data );
    }

    void create_and( const gate& a, const gate& b )
    {
        /* order inputs */
        gate left = a, right = b;
        if ( left.index > right.index )
        {
            std::swap( left, right );
        }

        gate node;
        node.children[0] = left.data;
        node.children[1] = right.data;

        const auto index = m_gates.size();
        node.index = index;
        node.complement = 0;
        m_gates.emplace_back( node );

        m_gates[left.index].info[0]++;
        m_gates[left.index].outputs.push_back( index );
        m_gates[right.index].info[0]++;
        m_gates[right.index].outputs.push_back( index );
    }

    gate create_not( const gate& a ) const
    {
        return !a;
    }

    const std::vector<GateId>& get_inputs() const
    {
        return m_inputs;
    }
    const std::vector<GateId>& get_outputs() const
    {
        return m_outputs;
    }
    const std::vector<gate>& get_gates() const
    {
        return m_gates;
    }

    void set_num_pis( const uint32_t& num_pis )
    {
        m_num_pis = num_pis;
        m_inputs.reserve( num_pis );
    }

    void set_num_pos( const uint32_t& num_pos )
    {
        m_num_pos = num_pos;
        m_outputs.reserve( num_pos );
    }
    void set_num_gates( const uint32_t& num_gates )
    {
        m_num_gates = num_gates;
        m_gates.reserve( num_gates );
    }

    void add_gate( const gate& gate )
    {
        m_gates.push_back( gate );
    }

    uint32_t get_num_pis() const
    {
        return m_num_pis;
    }

    uint32_t get_num_pos() const
    {
        return m_num_pos;
    }

    uint32_t get_num_gates() const
    {
        return m_num_gates;
    }

    static GateId data_to_index( uint32_t data )
    {
        return data >> 1;
    }

    static bool data_to_complement( uint32_t data )
    {
        return data & 1;
    }

    GateId create_learning_gate( const std::vector<GateId>& inputs )
    {
        assert( !inputs.empty() );
        gate node;
        node.type = GateType::OR;

        GateId new_id = m_gates.size();
        node.index = new_id;
        node.complement = 0;

        node.children[0] = inputs[0];
        node.children[1] = inputs.size() > 1 ? inputs[1] : inputs[0];
        node.fanins = inputs;

        m_gates.push_back( node );
        return new_id;
    }

    // The original four-argument API records all fanouts and watches every input.
    GateId create_or_learning_gate( const std::vector<GateId>& inputs, const std::vector<bool>& watched_values,
                                    Indirect_ImplicationTable& iitable,
                                    std::unordered_map<GateId, std::vector<bool>>& learn_watch_vals )
    {
        assert( !inputs.empty() && inputs.size() == watched_values.size() );
        const auto id = create_learning_gate( inputs );
        learn_watch_vals[id] = watched_values;
        for ( size_t i = 0; i < inputs.size(); ++i )
        {
            const auto input = inputs[i];
            m_gates[input].outputs.push_back( id );
            ++m_gates[input].info[0];
            iitable[watched_values[i]][input].push_back( id );
        }
        return id;
    }

    // Sweep uses temporary watched gates. Do not add them to the original fanout lists.
    GateId create_or_learning_gate( const std::vector<GateId>& inputs, const std::vector<bool>& watched_values,
                                    Indirect_ImplicationTable& iitable,
                                    std::unordered_map<GateId, std::vector<bool>>& learn_watch_vals,
                                    std::unordered_map<GateId, std::vector<bool>>& learn_watch_points,
                                    std::vector<IiPushLog>* ii_push_log = nullptr )
    {
        assert( inputs.size() == watched_values.size() );
        GateId new_id = create_learning_gate( inputs );
        learn_watch_vals[new_id] = watched_values;

        std::vector<bool> points( inputs.size(), false );

        for ( size_t i = 0; i < std::min<size_t>( 2, inputs.size() ); ++i )
        {
            points[i] = true;
            iitable[watched_values[i]][inputs[i]].push_back( new_id );
            if ( ii_push_log )
                ii_push_log->push_back( IiPushLog{ static_cast<uint8_t>( watched_values[i] ), inputs[i] } );
        }
        learn_watch_points[new_id] = std::move( points );
        return new_id;
    }

    void build_implication_table( Direct_ImplicationTable& ditable, Indirect_ImplicationTable& iitable,
                                  std::unordered_map<GateId, Watch_Values>& watch_vals ) const
    {
        initialize_implications(
            ditable, iitable, [&]( GateId id, Watch_Values values ) { watch_vals[id] = values; }, true );
    }

    template <class DirectTable, class IndirectTable>
    void build_implication_table( DirectTable& ditable, IndirectTable& iitable,
                                  std::vector<AndWatchData>& and_watches ) const
    {
        and_watches.resize( m_gates.size() );
        initialize_implications(
            ditable, iitable,
            [&]( GateId id, Watch_Values values ) { and_watches[id] = { values, { true, false, true } }; }, false );
    }

  private:
    template <class DirectTable, class IndirectTable, class SetValues>
    void initialize_implications( DirectTable& ditable, IndirectTable& iitable, SetValues set_values,
                                  bool watch_all_pins ) const
    {
        size_t num_gates = m_gates.size();
        for ( int val = 0; val < 2; val++ )
        {
            iitable[val].resize( num_gates );
        }
        for ( GateId id = m_inputs.size() + 1; id < m_gates.size(); ++id )
        {
            const gate& g = m_gates[id];
            GateId a = data_to_index( g.children[0] );
            GateId b = data_to_index( g.children[1] );
            bool a_wv = !data_to_complement( g.children[0] );
            bool b_wv = !data_to_complement( g.children[1] );
            constexpr bool id_wv = false;
            set_values( id, { a_wv, b_wv, id_wv } );

            // Both solving modes use the same direct implications.
            ditable[a][!a_wv].emplace_back( id, id_wv );
            ditable[b][!b_wv].emplace_back( id, id_wv );
            ditable[id][!id_wv].emplace_back( a, a_wv );
            ditable[id][!id_wv].emplace_back( b, b_wv );

            // CDCL can move its two watches. The sweep engine needs all three pins.
            iitable[a_wv][a].emplace_back( id );
            if ( watch_all_pins )
                iitable[b_wv][b].emplace_back( id );
            iitable[id_wv][id].emplace_back( id );
        }
    }

  public:
    bool is_pi_fast( GateId id ) const
    {
        return id != 0 && id <= m_num_pis;
    }

    // Restore the original gate count between sweep queries.
    void rollback_to( size_t sz )
    {
        m_gates.resize( sz );
    }

  private:
    std::vector<gate> m_gates;
    std::vector<GateId> m_inputs;
    std::vector<GateId> m_outputs;
    uint32_t m_num_pis{ 0u };
    uint32_t m_num_pos{ 0u };
    uint32_t m_num_gates{ 0u };
};

} // namespace cirsat

#endif // CIRSAT_AIG_HPP
