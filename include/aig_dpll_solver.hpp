/**
 * @file aig_dpll_solver.hpp
 * @brief Conflict-driven search over an AND-inverter graph.
 * @copyright Copyright (c) 2023- Zhufei Chu, Ningbo University. MIT License.
 */

#ifndef CIRSAT_AIG_DPLL_SOLVER_HPP
#define CIRSAT_AIG_DPLL_SOLVER_HPP

#include "aig.hpp"
#include "learned_arena.hpp"
#include "search_policy.hpp"
#include "solver_statistics.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace cirsat {

class aig_dpll_solver
{
  private:
    // Learned clauses live in the arena and never change the circuit observed by mffc_view.
    const aig_ntk& m_ntk;
    const bool m_check_frontier;
    GlueRestartSchedule schedule;
    FrontierTrail frontier;
    // Track clause quality separately from the rescaled VSIDS scores.
    std::vector<float> m_lbd_activity;

    std::vector<bool> m_values;
    std::vector<bool> m_assigned;
    std::vector<GateId> trail_node;
    // Only original gates have direct implications. IDs are dense and fixed.
    using DirectEdges = std::array<std::vector<std::pair<GateId, bool>>, 2>;
    std::vector<DirectEdges> di_table;
    struct IIWatcher {
        GateId gate;
        uint32_t blocker = 0;

        explicit IIWatcher( GateId gate_id ) : gate( gate_id )
        {
        }
        IIWatcher( GateId gate_id, GateId node, bool bad_value )
            : gate( gate_id ), blocker( ( node << 1 ) | uint32_t( bad_value ) )
        {
        }
    };
    std::array<std::vector<std::vector<IIWatcher>>, 2> ii_table;
    std::vector<AndWatchData> and_watches;
    LearnedArena arena;
    std::vector<float> m_activity;
    float m_activity_inc = 1.0f;
    // Smaller values decay past activity faster.
    float m_activity_decay = 0.95f;
    float m_activity_rescale = 1e-20f;
    std::vector<GateId> m_learnt_gate_ids;
    // Scale the learned gate limit by the original network size.
    float m_learnt_max_ratio = 1.5f;
    // Ordinary DI and AND reasons contain at most two predecessors.
    // Long reasons stay in the arena, so no per-gate heap allocation is needed.
    struct SmallReason {
        GateId data[2]{};
        uint8_t count = 0;
        void clear()
        {
            count = 0;
        }
        bool empty() const
        {
            return count == 0;
        }
        void push_back( GateId id )
        {
            if ( count >= 2 )
                throw std::logic_error( "oversized structural reason" );
            data[count++] = id;
        }
        const GateId* begin() const
        {
            return data;
        }
        const GateId* end() const
        {
            return data + count;
        }
    };
    std::vector<SmallReason> source;
    std::vector<GateId> bcp_queue;
    std::vector<uint32_t> level_seen;
    uint32_t level_epoch = 0;
    std::vector<GateId> learned_reason;
    std::vector<GateId> conf_lines;
    std::vector<int> decision_level;
    int cur_level = 0;
    uint32_t m_original_gate_size = 0;
    std::vector<uint32_t> m_inq_stamp;
    uint32_t m_inq_cur_stamp = 1;
    std::vector<uint32_t> m_seen_stamp;
    uint32_t m_seen_cur_stamp = 1;
    std::vector<GateId> m_tmp_clause;

    struct DecInfor {
        size_t trail_start_index;
        size_t undo_start = 0;
    };
    std::vector<DecInfor> mdi;

  public:
    explicit aig_dpll_solver( const aig_ntk& ntk, bool check_frontier = false )
        : m_ntk( ntk ), m_check_frontier( check_frontier ), m_values( ntk.get_gates().size(), false ),
          m_assigned( ntk.get_gates().size(), false ), arena( ntk.get_gates().size() )
    {

        scoped_solver_timer setup_timer( timing_phase::solver_setup );
        {
            scoped_solver_timer table_timer( timing_phase::implication_tables );
            di_table.resize( m_ntk.get_gates().size() );
            m_ntk.build_implication_table( di_table, ii_table, and_watches );
        }
        source.resize( m_ntk.get_gates().size() );
        decision_level.resize( m_ntk.get_gates().size(), -1 );
        learned_reason.resize( m_ntk.get_gates().size(), INVALID_GATE );
        level_seen.resize( source.size() + 1 );
        bcp_queue.reserve( 64 );
        trail_node.reserve( m_ntk.get_gates().size() );
        m_inq_stamp.resize( m_ntk.get_gates().size(), 0 );
        m_seen_stamp.resize( m_ntk.get_gates().size(), 0 );
        m_tmp_clause.reserve( 64 );
    }

    void assign_node( GateId id, bool val )
    {
        assert( id < m_values.size() );
        if ( m_assigned[id] )
        {
            assert( m_values[id] == val );
            return;
        }

        m_values[id] = val;
        m_assigned[id] = true;
        decision_level[id] = cur_level;
        trail_node.push_back( id );

        if ( id > m_ntk.get_num_pis() && !val && all_inputs_unassigned( id ) )
        {
            frontier.add( id, cur_level );
        }
    }
    bool all_inputs_unassigned( const GateId id )
    {
        const auto& g = m_ntk.get_gates()[id];
        for ( const auto& child : g.children )
        {
            GateId in_id = m_ntk.data_to_index( child );
            if ( m_assigned[in_id] )
                return false;
        }
        return true;
    }

    bool po_first()
    {
        scoped_solver_timer timer( timing_phase::output_init );
        mdi.clear();
        mdi.emplace_back();
        mdi.back().trail_start_index = trail_node.size();

        // AIG literal 0 is a fixed false gate, including inside ANDs.
        if ( !m_ntk.get_gates().empty() && !m_ntk.get_gates()[0].outputs.empty() )
        {
            assign_node( 0, false );
            if ( !BCP( 0 ) )
                return false;
        }
        for ( auto out : m_ntk.get_outputs() )
        {
            GateId out_id = m_ntk.data_to_index( out );
            bool out_comp = m_ntk.data_to_complement( out );
            if ( out_id == 0 )
            {
                // AIGER literals 0 and 1 denote constant false and true.
                if ( !out_comp )
                    return false;
                continue;
            }
            bool out_val = !out_comp;
            cur_level = 0;
            if ( m_assigned[out_id] )
            {
                if ( m_values[out_id] != out_val )
                    return false;
                continue;
            }
            assign_node( out_id, out_val );
            if ( !BCP( out_id ) )
                return false;
        }

        return true;
    }

    struct Branch {
        GateId id;
        bool value;
    };
    uint64_t positive_decisions = 0, mixed_votes = 0, tied_votes = 0, overrides = 0;

    // Count each parent gate once per polarity. The first occurrence breaks a tie.
    void check_branch( Branch chosen ) const
    {
        bool first = false, found = false;
        size_t score[2]{};
        GateId expected = INVALID_GATE;
        float high = -1;
        for ( GateId g : frontier.gates )
        {
            bool satisfied[2]{};
            for ( auto child : m_ntk.get_gates()[g].children )
            {
                const GateId id = m_ntk.data_to_index( child );
                const float act = m_activity[id];
                if ( act > high || ( act == high && id > expected ) )
                {
                    expected = id;
                    high = act;
                }
                if ( id != chosen.id )
                    continue;
                const bool inv = m_ntk.data_to_complement( child );
                if ( !found )
                {
                    first = inv;
                    found = true;
                }
                for ( unsigned v : { 0u, 1u } )
                    satisfied[v] |= !( bool( v ) ^ inv );
            }
            score[0] += satisfied[0];
            score[1] += satisfied[1];
        }
        const bool value = score[0] == score[1] ? first : score[1] > score[0];
        if ( !found || chosen.id != expected || chosen.value != value )
            throw std::logic_error( "decision differs from frontier oracle" );
    }

    Branch select_branch()
    {
        GateId best = INVALID_GATE;
        float high = -1.0f;
        bool first = false;
        size_t votes[2]{};
        auto consider = [&]( GateId id, uint32_t pin ) {
            const float value = m_activity[id];
            if ( value > high || ( value == high && id > best ) )
            {
                best = id;
                high = value;
                first = m_ntk.data_to_complement( pin );
                votes[0] = votes[1] = 0;
            }
            // Scores are fixed during this scan. A candidate that first beats
            // the running maximum cannot have appeared earlier and lost.
            if ( id == best )
                ++votes[m_ntk.data_to_complement( pin )];
        };
        auto scan = [&]( GateId g ) {
            const auto& children = m_ntk.get_gates()[g].children;
            const auto a = m_ntk.data_to_index( children[0] );
            const auto b = m_ntk.data_to_index( children[1] );
            if ( m_assigned[a] || m_assigned[b] )
                return false;
            consider( a, children[0] );
            // Identical pins give one vote. Opposite pins support both phases.
            if ( children[1] != children[0] )
                consider( b, children[1] );
            return true;
        };
        for ( size_t i = 0; i < frontier.gates.size(); )
        {
            if ( scan( frontier.gates[i] ) )
                ++i;
            else
                frontier.erase( i, cur_level );
        }
        if ( m_check_frontier )
            verify_frontier();
        if ( best == INVALID_GATE )
            return { best, false };
        const bool phase = votes[0] == votes[1] ? first : votes[1] > votes[0];
        if ( active_statistics )
        {
            mixed_votes += votes[0] && votes[1];
            tied_votes += votes[0] == votes[1];
            overrides += phase != first;
            positive_decisions += phase;
        }
        if ( m_check_frontier )
            check_branch( { best, phase } );
        return { best, phase };
    }

    // Slow oracle for tests. Compare the exact active set before every
    // decision and SAT exit, including the first branch following a restart.
    void verify_frontier()
    {
        std::vector<bool> actual( m_original_gate_size, false );
        for ( GateId g : frontier.gates )
        {
            if ( g <= m_ntk.get_num_pis() || g >= actual.size() || actual[g] )
                throw std::logic_error( "duplicate or invalid frontier gate" );
            actual[g] = true;
        }
        for ( GateId g = m_ntk.get_num_pis() + 1; g < m_original_gate_size; ++g )
            if ( actual[g] != ( m_assigned[g] && !m_values[g] && all_inputs_unassigned( g ) ) )
                throw std::logic_error( "frontier differs from full scan" );
    }

    void report_search() const
    {
        if ( active_statistics )
            std::cout << "c positive decisions : " << positive_decisions << '\n'
                      << "c mixed votes : " << mixed_votes << '\n'
                      << "c tied votes : " << tied_votes << '\n'
                      << "c vote overrides : " << overrides << '\n'
                      << "c raw lbd sum : " << schedule.lbd_sum() << '\n'
                      << "c glue clauses : " << schedule.glue_count << '\n';
    }

    void bump_activity( GateId id )
    {
        m_activity[id] += m_activity_inc;
        if ( m_activity[id] > 1e20f )
        {
            for ( auto& a : m_activity )
                a *= m_activity_rescale;
            m_activity_inc *= m_activity_rescale;
        }
    }
    void initialize_activity()
    {
        const auto& gates = m_ntk.get_gates();
        m_activity.resize( gates.size(), 0.0f );

        // Gate zero is the constant false node.
        for ( GateId id = 1; id < gates.size(); ++id )
        {
            m_activity[id] = static_cast<float>( gates[id].outputs.size() );

            // Account for both incoming edges of each AND.
            if ( id > m_ntk.get_num_pis() )
            {
                m_activity[id] += 2.0f;
            }
        }
    }

    void set_learned_reason( GateId implied, GateId clause )
    {
        source[implied].clear();
        if ( learned_reason[implied] != INVALID_GATE )
            throw std::logic_error( "assignment already has a reason" );
        arena.pin( clause );
        learned_reason[implied] = clause;
        if ( auto* detail = active_bcp_statistics )
        {
            ++detail->learned_reason_refs;
            detail->learned_reason_copies_avoided += arena.slot( clause ).length - 1;
        }
    }

    template <class Visit> void visit_reason( GateId implied, Visit visit ) const
    {
        GateId clause = learned_reason[implied];
        if ( clause == INVALID_GATE )
        {
            for ( GateId antecedent : source[implied] )
                visit( antecedent );
            return;
        }

        const auto lits = arena.view( clause );
        if ( auto* detail = active_bcp_statistics )
            detail->learned_reason_fanins_read += lits.length - 1;
        for ( uint32_t i = 0; i < lits.length; ++i )
        {
            const GateId antecedent = lits.gate( i );
            if ( antecedent != implied )
                visit( antecedent );
        }
    }

    bool propagate( std::vector<GateId>& queue )
    {
        scoped_solver_timer timer( timing_phase::propagation );
        auto* detail = active_bcp_statistics;
        // A stamp marks gates already queued during this propagation pass.
        ++m_inq_cur_stamp;
        // Clear the stamps on wraparound.
        if ( m_inq_cur_stamp == 0 )
        {
            std::fill( m_inq_stamp.begin(), m_inq_stamp.end(), 0 );
            m_inq_cur_stamp = 1;
        }
        auto enqueue = [&]( GateId x ) {
            if ( m_inq_stamp[x] != m_inq_cur_stamp )
            {
                m_inq_stamp[x] = m_inq_cur_stamp;
                queue.push_back( x );
            }
        };

        while ( !queue.empty() )
        {
            GateId id = queue.back();
            queue.pop_back();
            count_statistic( &solver_statistics::propagations );

            bool val = m_values[id];

            // Propagate direct implications before scanning watches.
            {
                for ( const auto& [next, next_val] : di_table[id][val] )
                {
                    if ( detail )
                        ++detail->di_edges;
                    if ( m_assigned[next] )
                    {
                        if ( m_values[next] != next_val )
                        {
                            conf_lines.clear();
                            // Start from the violated binary constraint so resolution cannot skip the first UIP.
                            conf_lines.push_back( id );
                            conf_lines.push_back( next );
                            count_statistic( &solver_statistics::conflicts );
                            return false;
                        }
                        continue;
                    }
                    auto& src = source[next];
                    src.clear();
                    src.push_back( id );
                    assign_node( next, next_val );
                    enqueue( next );
                }
            }

            // Compact the watch list in place, retaining any unprocessed tail on conflict.
            auto& wlist = ii_table[val][id];
            // Newly appended watches belong to a later scan.
            const size_t end = wlist.size();
            size_t j = 0;
            auto keep_watch_tail = [&]( size_t first ) {
                if ( j == first )
                    return;
                for ( ; first < wlist.size(); ++first )
                {
                    wlist[j++] = wlist[first];
                }
                wlist.erase( wlist.begin() + j, wlist.end() );
            };

            for ( size_t i = 0; i < end; ++i )
            {
                IIWatcher watcher = wlist[i];
                GateId out = watcher.gate;

                // Check the original AND constraint.
                if ( out < m_original_gate_size )
                {
                    if ( detail )
                        ++detail->and_watchers;
                    const auto& g = m_ntk.get_gates()[out];
                    GateId left_node = m_ntk.data_to_index( g.children[0] );
                    GateId right_node = m_ntk.data_to_index( g.children[1] );

                    auto& watch = and_watches[out];
                    bool left_wv = watch.bad_values.input1;
                    bool right_wv = watch.bad_values.input2;
                    bool out_wv = watch.bad_values.output;
                    auto& wp = watch.watched_pins;

                    bool still_watch = false;
                    if ( id == left_node )
                        still_watch = wp.input1 && ( val == left_wv );
                    else if ( id == right_node )
                        still_watch = wp.input2 && ( val == right_wv );
                    else if ( id == out )
                        still_watch = wp.output && ( val == out_wv );
                    else
                        still_watch = false;

                    if ( !still_watch )
                    {
                        if ( detail )
                            ++detail->stale_and_watchers;
                        // Omit stale entries from the compacted list.
                        continue;
                    }

                    bool left_match = m_assigned[left_node] && ( m_values[left_node] == left_wv );
                    bool right_match = m_assigned[right_node] && ( m_values[right_node] == right_wv );
                    bool out_match = m_assigned[out] && ( m_values[out] == out_wv );

                    int wv_count = int( left_match ) + int( right_match ) + int( out_match );
                    int assigned_count =
                        int( m_assigned[left_node] ) + int( m_assigned[right_node] ) + int( m_assigned[out] );

                    if ( assigned_count == 3 )
                    {
                        if ( ( wv_count == 3 ) || ( wv_count == 0 ) ||
                             ( wv_count == 1 && ( left_match || right_match ) ) )
                        {
                            conf_lines.clear();
                            conf_lines.push_back( left_node );
                            conf_lines.push_back( right_node );
                            conf_lines.push_back( out );
                            count_statistic( &solver_statistics::conflicts );
                            if ( detail && j < i )
                                ++detail->interrupted_compactions;
                            keep_watch_tail( i );
                            return false;
                        }
                        wlist[j++] = watcher;
                        continue;
                    }

                    if ( wv_count < assigned_count )
                    {
                        wlist[j++] = watcher;
                        continue;
                    }

                    // Move only the triggered watch, keeping two distinct pins watched.
                    if ( assigned_count == 1 )
                    {
                        GateId new_watch_node = INVALID_GATE;
                        bool new_watch_val = false;
                        bool moved = false;

                        auto try_move_to = [&]( bool& old_wp, bool& new_wp, GateId new_node, bool new_val ) {
                            if ( new_wp )
                                return false;
                            old_wp = false;
                            new_wp = true;
                            new_watch_node = new_node;
                            new_watch_val = new_val;
                            return true;
                        };

                        if ( id == left_node && wp.input1 )
                        {
                            if ( try_move_to( wp.input1, wp.input2, right_node, right_wv ) )
                                moved = true;
                            else if ( try_move_to( wp.input1, wp.output, out, out_wv ) )
                                moved = true;
                        }
                        else if ( id == right_node && wp.input2 )
                        {
                            if ( try_move_to( wp.input2, wp.input1, left_node, left_wv ) )
                                moved = true;
                            else if ( try_move_to( wp.input2, wp.output, out, out_wv ) )
                                moved = true;
                        }
                        else if ( id == out && wp.output )
                        {
                            if ( try_move_to( wp.output, wp.input1, left_node, left_wv ) )
                                moved = true;
                            else if ( try_move_to( wp.output, wp.input2, right_node, right_wv ) )
                                moved = true;
                        }

                        if ( moved )
                        {
                            ii_table[new_watch_val][new_watch_node].emplace_back( out );
                            // The new list owns this watch, so omit it from the old list.
                            continue;
                        }
                        else
                        {
                            wlist[j++] = watcher;
                            continue;
                        }
                    }

                    // Two matching pins force the remaining pin away from its forbidden value.
                    if ( assigned_count == 2 )
                    {
                        if ( !m_assigned[left_node] )
                        {
                            auto& src = source[left_node];
                            src.clear();
                            src.push_back( right_node );
                            src.push_back( out );
                            assign_node( left_node, !left_wv );
                            enqueue( left_node );
                        }
                        if ( !m_assigned[right_node] )
                        {
                            auto& src = source[right_node];
                            src.clear();
                            src.push_back( left_node );
                            src.push_back( out );
                            assign_node( right_node, !right_wv );
                            enqueue( right_node );
                        }
                        if ( !m_assigned[out] )
                        {
                            auto& src = source[out];
                            src.clear();
                            src.push_back( left_node );
                            src.push_back( right_node );
                            assign_node( out, true );
                            enqueue( out );
                        }
                        wlist[j++] = watcher;
                        continue;
                    }

                    wlist[j++] = watcher;
                    continue;
                }

                // Propagate a learned clause.
                if ( detail )
                    ++detail->learned_watchers;
                // A cached literal can satisfy the clause even after its watch moves.
                GateId blocker = m_ntk.data_to_index( watcher.blocker );
                if ( m_assigned[blocker] && m_values[blocker] != m_ntk.data_to_complement( watcher.blocker ) )
                {
                    if ( detail )
                        ++detail->learned_blocker_hits;
                    wlist[j++] = watcher;
                    continue;
                }
                auto& watches = arena.slot( out );
                const auto lits = arena.view( out );
                auto& first = watches.positions[0];
                auto& second = watches.positions[1];
                auto matches_trigger = [&]( size_t pos ) {
                    if ( detail )
                    {
                        ++detail->learned_fanins;
                        ++detail->learned_trigger_fanins;
                    }
                    return lits.gate( pos ) == id && lits.bad( pos ) == val;
                };
                if ( !matches_trigger( first ) )
                {
                    if ( !matches_trigger( second ) )
                    {
                        if ( detail )
                            ++detail->stale_learned_watchers;
                        continue;
                    }
                    std::swap( first, second );
                }

                if ( detail )
                    ++detail->learned_fanins;
                GateId other = lits.gate( second );
                IIWatcher refreshed( out, other, lits.bad( second ) );
                if ( m_assigned[other] && m_values[other] != lits.bad( second ) )
                {
                    wlist[j++] = refreshed;
                    continue;
                }

                bool moved = false;
                for ( uint32_t pos = 0; pos < lits.length; ++pos )
                {
                    if ( pos == first || pos == second )
                        continue;
                    if ( detail )
                        ++detail->learned_fanins;
                    GateId candidate = lits.gate( pos );
                    if ( m_assigned[candidate] && m_values[candidate] == lits.bad( pos ) )
                        continue;

                    first = pos;
                    ii_table[lits.bad( pos )][candidate].push_back( refreshed );
                    moved = true;
                    break;
                }
                if ( moved )
                    continue;

                if ( m_assigned[other] )
                {
                    count_statistic( &solver_statistics::conflicts );
                    conf_lines.resize( lits.length );
                    for ( uint32_t k = 0; k < lits.length; ++k )
                        conf_lines[k] = lits.gate( k );
                    if ( detail && j < i )
                        ++detail->interrupted_compactions;
                    keep_watch_tail( i );
                    return false;
                }

                set_learned_reason( other, out );
                assign_node( other, !lits.bad( second ) );
                enqueue( other );
                wlist[j++] = refreshed;
            }

            keep_watch_tail( end );
        }
        return true;
    }

    bool BCP( GateId start )
    {
        // Conflict handling starts only after propagate has returned.
        bcp_queue.clear();
        bcp_queue.push_back( start );
        return propagate( bcp_queue );
    }

    void backtrack( int target_level )
    {
        scoped_solver_timer timer( timing_phase::backtrack );
        if ( target_level >= cur_level )
            return;
        const auto& frame = mdi[target_level + 1];
        const size_t keep_trail_index = frame.trail_start_index;
        for ( int i = (int)trail_node.size() - 1; i >= (int)keep_trail_index; --i )
        {
            GateId n = trail_node[i];
            m_assigned[n] = false;
            decision_level[n] = -1;
            source[n].clear();
            if ( learned_reason[n] != INVALID_GATE )
            {
                arena.unpin( learned_reason[n] );
                learned_reason[n] = INVALID_GATE;
            }
        }
        trail_node.resize( keep_trail_index );
        frontier.restore( frame.undo_start );
        mdi.resize( target_level + 1 );
        cur_level = target_level;
    }

    void restart_to_level0()
    {
        scoped_solver_timer timer( timing_phase::restart );
        count_statistic( &solver_statistics::restarts );
        backtrack( 0 );
        conf_lines.clear();
    }

    // The composite score penalizes long clauses and rewards high average activity.
    double compute_circuit_lbd( const std::vector<GateId>& clause )
    {
        if ( ++level_epoch == 0 )
        {
            std::fill( level_seen.begin(), level_seen.end(), 0 );
            level_epoch = 1;
        }
        int lbd = 0;
        double influence = 0.0;

        for ( GateId g : clause )
        {
            int lvl = decision_level[g];
            if ( lvl > 0 && level_seen[lvl] != level_epoch )
            {
                level_seen[lvl] = level_epoch;
                ++lbd;
            }
            // Log scaling keeps large activities from dominating the level count.
            influence += std::log2( 1.0 + static_cast<double>( m_lbd_activity[g] ) );
        }

        schedule.observe( lbd );
        int size = static_cast<int>( clause.size() );
        double avg_influence = ( size > 0 ) ? influence / size : 0.0;

        return static_cast<double>( lbd ) + 0.3 * std::log2( 1.0 + size ) - 0.2 * avg_influence;
    }

    void remove_learnt_from_watch( GateId g )
    {
        const auto lits = arena.view( g );
        for ( uint32_t pos : arena.slot( g ).positions )
        {
            auto& list = ii_table[lits.bad( pos )][lits.gate( pos )];
            auto it = std::find_if( list.begin(), list.end(), [g]( const IIWatcher& w ) { return w.gate == g; } );
            if ( it == list.end() )
                throw std::logic_error( "missing watch on detach" );
            list.erase( it );
        }
        arena.detach( g );
    }

    void delete_low_quality_learnt_gates()
    {
        uint32_t max_learnt = static_cast<uint32_t>( m_original_gate_size * m_learnt_max_ratio );
        if ( m_learnt_gate_ids.size() <= max_learnt )
            return;

        // Limit each reduction to roughly a tenth of the learned gates.
        uint32_t to_delete = m_learnt_gate_ids.size() / 10;
        if ( to_delete == 0 )
            to_delete = 1;

        std::vector<std::pair<GateId, double>> candidates;
        for ( GateId g : m_learnt_gate_ids )
        {
            candidates.emplace_back( g, arena.slot( g ).score );
        }

        // Visit the worst scores first and retain all clauses at or below the median.
        std::sort( candidates.begin(), candidates.end(),
                   []( const auto& a, const auto& b ) { return a.second > b.second; } );

        uint32_t deleted = 0;
        double median_lbd = 0.0;
        if ( !candidates.empty() )
        {
            median_lbd = candidates[candidates.size() / 2].second;
        }

        for ( const auto& [g, lbd] : candidates )
        {
            if ( deleted >= to_delete )
                break;
            if ( lbd <= median_lbd )
                break;
            remove_learnt_from_watch( g );
            deleted++;
        }

        m_learnt_gate_ids.erase( std::remove_if( m_learnt_gate_ids.begin(), m_learnt_gate_ids.end(),
                                                 [&]( GateId g ) { return arena.slot( g ).detached; } ),
                                 m_learnt_gate_ids.end() );
        arena.collect();
    }

    void next_seen_stamp()
    {
        ++m_seen_cur_stamp;
        if ( m_seen_cur_stamp == 0 )
        {
            std::fill( m_seen_stamp.begin(), m_seen_stamp.end(), 0 );
            m_seen_cur_stamp = 1;
        }
    }

    // Each gate in the conflict clause denotes its current forbidden value.
    void analyze_first_uip( int& backjump )
    {
        size_t open = 0;
        backjump = 0;
        m_tmp_clause.clear();
        m_tmp_clause.push_back( INVALID_GATE );
        auto visit = [&]( GateId id ) {
            const int level = decision_level[id];
            if ( level == 0 || m_seen_stamp[id] == m_seen_cur_stamp )
                return;
            if ( level < 0 || level > cur_level )
                throw std::logic_error( "invalid assignment in conflict reason" );
            m_seen_stamp[id] = m_seen_cur_stamp;
            // The seen stamp ensures a single VSIDS bump per gate in this resolution.
            bump_activity( id );
            if ( level == cur_level )
                ++open;
            else
                m_tmp_clause.push_back( id );
        };
        for ( GateId id : conf_lines )
            visit( id );
        // The trail is in assignment order even when the BCP queue is LIFO.
        for ( size_t pos = trail_node.size(); pos > mdi.back().trail_start_index; )
        {
            GateId id = trail_node[--pos];
            if ( m_seen_stamp[id] != m_seen_cur_stamp )
                continue;
            if ( --open == 0 )
            {
                m_tmp_clause[0] = id;
                break;
            }
            if ( learned_reason[id] == INVALID_GATE && source[id].empty() )
                throw std::logic_error( "missing reason before first UIP" );
            visit_reason( id, visit );
        }
        if ( m_tmp_clause[0] == INVALID_GATE )
            throw std::logic_error( "no current-level UIP on trail" );
        conf_lines.swap( m_tmp_clause );
        if ( conf_lines.size() > 1 )
        {
            auto second = conf_lines.begin() + 1;
            auto highest = std::max_element(
                second, conf_lines.end(), [&]( GateId a, GateId b ) { return decision_level[a] < decision_level[b]; } );
            std::iter_swap( second, highest );
            backjump = decision_level[*second];
        }
    }

    bool conflict()
    {
        scoped_solver_timer timer( timing_phase::conflict );
        if ( cur_level == 0 || conf_lines.empty() )
            return false;
        int second_level = 0;
        {
            scoped_solver_timer analysis_timer( timing_phase::resolution );
            next_seen_stamp();
            analyze_first_uip( second_level );
        }
        record_analysis( conf_lines.size(), cur_level - second_level );
        for ( GateId id : conf_lines )
            m_lbd_activity[id] += 1.0f;
        m_activity_inc /= m_activity_decay;
        if ( conf_lines.size() == 1 )
        {
            schedule.observe( 1 );
            GateId uip = conf_lines[0];
            int uip_val = 1 - m_values[uip];
            backtrack( 0 );
            assign_node( uip, uip_val );
            conf_lines.clear();
            if ( !BCP( uip ) )
            {
                if ( !conflict() )
                {
                    return false;
                }
            }
            return true;
        }

        GateId uip = conf_lines[0];
        const double lbd = compute_circuit_lbd( conf_lines );
        const GateId learn_gate = arena.add( conf_lines, m_values, lbd );
        for ( size_t pos : { 0u, 1u } )
        {
            const GateId id = conf_lines[pos], other = conf_lines[1 - pos];
            ii_table[m_values[id]][id].emplace_back( learn_gate, other, m_values[other] );
        }
        count_statistic( &solver_statistics::learned );
        m_learnt_gate_ids.push_back( learn_gate );

        int uip_val = !m_values[uip];
        backtrack( second_level );
        // Pin before reduction: even the just-created clause may be selected.
        set_learned_reason( uip, learn_gate );
        delete_low_quality_learnt_gates();

        // Propagate the asserting literal after the backjump.
        assign_node( uip, uip_val );
        conf_lines.clear();
        if ( !BCP( uip ) )
        {
            if ( !conflict() )
            {
                return false;
            }
        }
        return true;
    }

    bool cdcl_search( std::vector<bool>& input_vals )
    {
        scoped_solver_timer timer( timing_phase::cdcl_search );
        if ( mdi.empty() )
        {
            mdi.emplace_back();
            mdi.back().trail_start_index = trail_node.size();
        }
        conf_lines.clear();

        while ( true )
        {
            const auto [gate, phase] = select_branch();
            if ( gate == INVALID_GATE )
            {
                for ( GateId pi : m_ntk.get_inputs() )
                {
                    if ( m_assigned[pi] )
                    {
                        input_vals[pi - 1] = m_values[pi];
                    }
                    else
                    {
                        input_vals[pi - 1] = 0;
                    }
                }
                return true;
            }

            cur_level++;
            count_statistic( &solver_statistics::decisions );
            mdi.push_back( { trail_node.size(), frontier.mark() } );

            assign_node( gate, phase );

            if ( !BCP( gate ) )
            {

                if ( !conflict() )
                {
                    return false;
                }

                if ( schedule.due( cur_level ) )
                    restart_to_level0();
            }
        }
    }

    void report_arena() const
    {
        if ( !active_statistics )
            return;
        std::cout << "c arena slots : " << arena.slot_count() << '\n'
                  << "c arena reuses : " << arena.reused << '\n'
                  << "c arena collections : " << arena.collections << '\n'
                  << "c arena deferred : " << arena.deferred << '\n';
    }

    bool solve( std::vector<bool>& solution )
    {
        scoped_solver_timer timer( timing_phase::solve );
        m_original_gate_size = m_ntk.get_gates().size();
        solution.resize( m_ntk.get_inputs().size() );
        initialize_activity();
        m_lbd_activity = m_activity;
        return po_first() && cdcl_search( solution );
    }
};

inline std::pair<bool, std::optional<std::vector<bool>>> solve_aig( const aig_ntk& ntk, bool check_frontier )
{
    aig_dpll_solver solver( ntk, check_frontier );
    std::vector<bool> solution;

    bool is_sat = solver.solve( solution );
    solver.report_search();
    solver.report_arena();

    if ( is_sat )
    {
        return { true, std::move( solution ) };
    }
    else
    {
        return { false, std::nullopt };
    }
}

inline std::pair<bool, std::optional<std::vector<bool>>> solve_aig( const aig_ntk& ntk )
{
    return solve_aig( ntk, false );
}

} // namespace cirsat

#endif // CIRSAT_AIG_DPLL_SOLVER_HPP
