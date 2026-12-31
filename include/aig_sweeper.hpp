/**
 * @file aig_sweeper.hpp
 * @brief DPLL algorithm with sweeping/cone filtering features
 */

#ifndef CIRSAT_AIG_SWEEPER_HPP
#define CIRSAT_AIG_SWEEPER_HPP

#include "aig.hpp"
#include "solver_statistics.hpp"
#include <algorithm>
#include <optional>

namespace cirsat {

// Restrict propagation to the selected output cone during a sweep.
class aig_sweep_solver
{
  private:
    aig_ntk& m_ntk;
    bool m_enable_cone_filtering = false;
    std::vector<bool> m_values;
    std::vector<bool> m_assigned;
    std::vector<GateId> trail_node;
    Direct_ImplicationTable di_table;
    Indirect_ImplicationTable ii_table;
    std::unordered_map<GateId, Watch_Values> watch_vals;
    std::unordered_map<GateId, std::vector<bool>> learn_watch_points;
    std::unordered_map<GateId, std::vector<bool>> learn_watch_vals;
    std::vector<std::vector<GateId>> source;
    std::vector<GateId> conf_lines;
    std::vector<int> decision_level;
    int cur_level = 0;
    uint32_t m_original_gate_size = 0;
    std::vector<uint32_t> cone_mark;
    std::vector<GateId> cone_list;
    std::vector<uint32_t> m_inq_stamp;
    uint32_t m_inq_cur_stamp = 1;
    std::vector<uint32_t> m_seen_stamp;
    uint32_t m_seen_cur_stamp = 1;
    std::vector<uint32_t> m_expand_stamp;
    uint32_t m_expand_cur_stamp = 1;
    std::vector<GateId> m_tmp_clause;
    std::vector<IiPushLog> m_ii_push_log;

    struct DecInfor {
        size_t trail_start_index;
        uint32_t dec_line;
        std::unordered_set<GateId> j_nodes;
    };
    std::vector<DecInfor> mdi;

  public:
    explicit aig_sweep_solver( aig_ntk& ntk )
        : m_ntk( ntk ), m_values( ntk.get_gates().size(), false ), m_assigned( ntk.get_gates().size(), false )
    {
        scoped_solver_timer setup_timer( timing_phase::solver_setup );
        {
            scoped_solver_timer table_timer( timing_phase::implication_tables );
            // Sweep never moves structural watches. Register both fanins and the gate output.
            m_ntk.build_implication_table( di_table, ii_table, watch_vals );
        }
        source.resize( m_ntk.get_gates().size() );
        decision_level.resize( m_ntk.get_gates().size(), -1 );
        for ( auto& v : source )
            v.reserve( 2 );
        trail_node.reserve( m_ntk.get_gates().size() );
        cone_mark.resize( m_ntk.get_gates().size(), 0 );
        m_inq_stamp.resize( m_ntk.get_gates().size(), 0 );
        m_seen_stamp.resize( m_ntk.get_gates().size(), 0 );
        m_expand_stamp.resize( m_ntk.get_gates().size(), 0 );
        m_tmp_clause.reserve( 64 );
        m_ii_push_log.reserve( 256 );
    }

    void enable_cone_mode()
    {
        m_enable_cone_filtering = true;
    }
    void disable_cone_mode()
    {
        m_enable_cone_filtering = false;
    }

    inline void ii_push( bool val, GateId node, GateId out )
    {
        ii_table[val][node].push_back( out );
        m_ii_push_log.push_back( IiPushLog{ (uint8_t)val, node } );
    }

    void mark_cone( GateId id )
    {
        if ( cone_mark[id] )
        {
            cone_mark[id]++;
            return;
        }
        cone_mark[id] = 1;
        cone_list.push_back( id );
        if ( id == 0 || m_ntk.is_pi_fast( id ) )
            return;
        const gate& g = m_ntk.get_gates()[id];
        for ( auto c : g.children )
        {
            mark_cone( m_ntk.data_to_index( c ) );
        }
    }

    void mark_cone_from_po( size_t po_index )
    {
        auto& outputs = m_ntk.get_outputs();
        GateId out_id = m_ntk.data_to_index( outputs[po_index] );
        mark_cone( out_id );
    }

    void clear_cone_mark()
    {
        for ( GateId id : cone_list )
        {
            cone_mark[id] = 0;
        }
        cone_list.clear();
    }

    void reset()
    {
        scoped_solver_timer timer( timing_phase::sweep_reset );
        if ( mdi.empty() )
            return;
        size_t keep_index = mdi[0].trail_start_index;
        for ( int i = (int)trail_node.size() - 1; i >= (int)keep_index; --i )
        {
            GateId n = trail_node[i];
            m_assigned[n] = false;
            decision_level[n] = -1;
            source[n].clear();
        }
        trail_node.resize( keep_index );
        mdi.resize( 1 );
        cur_level = 0;
        conf_lines.clear();
        for ( auto& src : source )
            src.clear();

        for ( int i = (int)m_ii_push_log.size() - 1; i >= 0; --i )
        {
            const auto& e = m_ii_push_log[i];
            auto& vec = ii_table[e.val][e.node];
            if ( !vec.empty() )
                vec.pop_back();
        }
        m_ii_push_log.clear();

        m_ntk.rollback_to( m_original_gate_size );
        learn_watch_vals.clear();
        learn_watch_points.clear();
        m_inq_stamp.resize( m_original_gate_size );
        m_seen_stamp.resize( m_original_gate_size );
        m_expand_stamp.resize( m_original_gate_size );
        m_values.resize( m_original_gate_size );
        m_assigned.resize( m_original_gate_size );
        decision_level.resize( m_original_gate_size );
        source.resize( m_original_gate_size );
        cone_mark.resize( m_original_gate_size );
    }

    bool assign_po0_and_propagate( size_t po_index )
    {
        auto& outputs = m_ntk.get_outputs();
        if ( po_index >= outputs.size() )
            return false;
        GateId po_gate = m_ntk.data_to_index( outputs[po_index] );
        bool po_comp = m_ntk.data_to_complement( outputs[po_index] );
        bool po_val = false ^ po_comp;
        assign_node( po_gate, po_val );
        return BCP( po_gate );
    }

    void assign_node( GateId id, bool val )
    {
        if ( m_enable_cone_filtering && !cone_mark[id] )
            return;
        if ( m_assigned[id] )
            return;
        m_values[id] = val;
        m_assigned[id] = true;
        decision_level[id] = cur_level;
        trail_node.push_back( id );
        if ( id > m_ntk.get_num_pis() && !val && all_inputs_unassigned( id ) )
        {
            mdi.back().j_nodes.insert( id );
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

    void clean_jnodes( std::unordered_set<GateId>& jnodes )
    {
        for ( auto it = jnodes.begin(); it != jnodes.end(); )
        {
            GateId id = *it;
            bool output_is_zero = m_assigned[id] && ( m_values[id] == false );
            bool inputs_unassigned = all_inputs_unassigned( id );
            if ( !( output_is_zero && inputs_unassigned ) )
            {
                it = jnodes.erase( it );
            }
            else
                ++it;
        }
    }

    bool po_first_single( size_t po_index, bool value )
    {
        scoped_solver_timer timer( timing_phase::output_init );
        mdi.clear();
        mdi.emplace_back();
        mdi.back().trail_start_index = trail_node.size();
        auto& outputs = m_ntk.get_outputs();
        if ( po_index >= outputs.size() )
            return false;
        GateId out_id = m_ntk.data_to_index( outputs[po_index] );
        bool out_comp = m_ntk.data_to_complement( outputs[po_index] );
        bool out_val = value ^ out_comp;
        cur_level = 0;
        mdi[0].dec_line = out_id;
        if ( out_id == 0 )
            return !out_val;
        if ( cone_mark[0] && !m_assigned[0] )
        {
            assign_node( 0, false );
            if ( !BCP( 0 ) )
                return false;
        }
        if ( m_assigned[out_id] )
        {
            if ( m_values[out_id] != out_val )
            {
                count_statistic( &solver_statistics::conflicts );
                return false;
            }
            return BCP( out_id );
        }
        assign_node( out_id, out_val );
        return BCP( out_id );
    }

    GateId pick_from_j_node()
    {
        if ( mdi.empty() )
            return INVALID_GATE;
        auto& jnodes = mdi.back().j_nodes;
        if ( jnodes.empty() )
            return INVALID_GATE;

        GateId best_gate = INVALID_GATE;
        size_t max_score = 0;
        for ( GateId j : jnodes )
        {
            if ( m_enable_cone_filtering && !cone_mark[j] )
                continue;
            const auto& gate = m_ntk.get_gates()[j];
            for ( size_t i = 0; i < gate.children.size(); i++ )
            {
                auto child = gate.children[i];
                GateId in_id = m_ntk.data_to_index( child );
                if ( ( m_enable_cone_filtering && !cone_mark[in_id] ) || m_assigned[in_id] )
                    continue;
                size_t score = cone_mark[in_id];
                if ( score > max_score )
                {
                    max_score = score;
                    best_gate = in_id;
                }
            }
        }
        return best_gate;
    }

    bool propagate( std::vector<GateId>& queue )
    {
        scoped_solver_timer timer( timing_phase::propagation );
        ++m_inq_cur_stamp;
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
            if ( m_enable_cone_filtering && !cone_mark[id] )
                continue;
            count_statistic( &solver_statistics::propagations );
            bool val = m_values[id];
            if ( auto it = di_table.find( id ); it != di_table.end() )
            {
                for ( const auto& [next, next_val] : it->second[val] )
                {
                    if ( m_enable_cone_filtering && !cone_mark[next] )
                        continue;
                    if ( m_assigned[next] )
                    {
                        if ( m_values[next] != next_val )
                        {
                            conf_lines.clear();
                            conf_lines = source[id];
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
            for ( const auto& out : ii_table[val][id] )
            {
                if ( m_enable_cone_filtering && !cone_mark[out] )
                    continue;
                if ( out < m_original_gate_size )
                {
                    const auto& gate = m_ntk.get_gates()[out];
                    GateId left_node = m_ntk.data_to_index( gate.children[0] );
                    GateId right_node = m_ntk.data_to_index( gate.children[1] );
                    const auto& wv = watch_vals.at( out );
                    bool left_wv = wv.input1, right_wv = wv.input2, out_wv = wv.output;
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
                            return false;
                        }
                        continue;
                    }
                    if ( wv_count < assigned_count )
                        continue;
                    if ( assigned_count == 1 )
                        continue;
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
                    }
                }
                else
                {
                    const auto& lg = m_ntk.get_gates()[out];
                    const auto& fanins = lg.fanins;
                    const auto& lwv_it = learn_watch_vals.find( out );
                    if ( lwv_it == learn_watch_vals.end() )
                        continue;
                    const std::vector<bool>& lwv = lwv_it->second;
                    auto lp_it = learn_watch_points.find( out );
                    if ( lp_it == learn_watch_points.end() )
                        continue;
                    std::vector<bool>& lpoints = lp_it->second;
                    size_t k = fanins.size(), count_watch = 0, count_unassigned = 0;
                    GateId last_unassigned = INVALID_GATE;
                    size_t idx_trig = SIZE_MAX;
                    for ( size_t i = 0; i < k; ++i )
                        if ( fanins[i] == id )
                        {
                            idx_trig = i;
                            break;
                        }
                    if ( idx_trig != SIZE_MAX && !lpoints[idx_trig] )
                        continue;
                    bool satisfied = false;
                    for ( size_t i = 0; i < k; ++i )
                    {
                        GateId fin = fanins[i];
                        if ( !m_assigned[fin] )
                        {
                            ++count_unassigned;
                            last_unassigned = fin;
                        }
                        else
                        {
                            if ( m_values[fin] == lwv[i] )
                                ++count_watch;
                            else
                            {
                                satisfied = true;
                                break;
                            }
                        }
                    }
                    if ( satisfied )
                        continue;
                    if ( idx_trig != SIZE_MAX && lpoints[idx_trig] && count_unassigned >= 2 )
                    {
                        size_t new_idx = SIZE_MAX;
                        for ( size_t i = 0; i < k; ++i )
                        {
                            if ( i == idx_trig || lpoints[i] )
                                continue;
                            GateId fin = fanins[i];
                            if ( !m_assigned[fin] )
                            {
                                new_idx = i;
                                break;
                            }
                        }
                        if ( new_idx != SIZE_MAX )
                        {
                            lpoints[idx_trig] = false;
                            lpoints[new_idx] = true;
                            GateId new_fin = fanins[new_idx];
                            bool new_wv = lwv[new_idx];
                            ii_push( new_wv, new_fin, out );
                            continue;
                        }
                    }
                    if ( count_watch == k )
                    {
                        conf_lines.clear();
                        conf_lines = fanins;
                        count_statistic( &solver_statistics::conflicts );
                        return false;
                    }
                    if ( count_unassigned == 1 && count_watch == k - 1 && last_unassigned != INVALID_GATE )
                    {
                        size_t idx = SIZE_MAX;
                        for ( size_t i = 0; i < k; ++i )
                            if ( fanins[i] == last_unassigned )
                            {
                                idx = i;
                                break;
                            }
                        if ( idx == SIZE_MAX )
                            continue;
                        bool assign_val = !lwv[idx];
                        auto& src = source[last_unassigned];
                        src.clear();
                        for ( size_t i = 0; i < k; ++i )
                            if ( i != idx )
                                src.push_back( fanins[i] );
                        assign_node( last_unassigned, assign_val );
                        enqueue( last_unassigned );
                    }
                }
            }
        }
        return true;
    }

    bool BCP( GateId start )
    {
        if ( m_enable_cone_filtering && !cone_mark[start] )
            return true;
        std::vector<GateId> queue;
        queue.reserve( 64 );
        queue.push_back( start );
        return propagate( queue );
    }

    void backtrack( int target_level )
    {
        scoped_solver_timer timer( timing_phase::backtrack );
        if ( target_level >= cur_level )
            return;
        size_t keep_trail_index = ( target_level + 1 < (int)mdi.size() ) ? mdi[target_level + 1].trail_start_index
                                                                         : mdi[target_level].trail_start_index;
        for ( int i = (int)trail_node.size() - 1; i >= (int)keep_trail_index; --i )
        {
            GateId n = trail_node[i];
            m_assigned[n] = false;
            decision_level[n] = -1;
            source[n].clear();
        }
        trail_node.resize( keep_trail_index );
        mdi.resize( target_level + 1 );
        cur_level = target_level;
    }

    bool conflict()
    {
        scoped_solver_timer timer( timing_phase::conflict );
        if ( conf_lines.empty() )
            return false;
        ++m_seen_cur_stamp;
        if ( m_seen_cur_stamp == 0 )
        {
            std::fill( m_seen_stamp.begin(), m_seen_stamp.end(), 0 );
            m_seen_cur_stamp = 1;
        }
        auto mark = [&]( GateId x ) { m_seen_stamp[x] = m_seen_cur_stamp; };
        auto is_marked = [&]( GateId x ) -> bool { return m_seen_stamp[x] == m_seen_cur_stamp; };
        for ( GateId x : conf_lines )
            mark( x );
        do
        {
            m_tmp_clause.clear();
            m_tmp_clause.reserve( conf_lines.size() );
            for ( GateId x : conf_lines )
            {
                if ( decision_level[x] != 0 )
                    m_tmp_clause.push_back( x );
            }
            conf_lines.swap( m_tmp_clause );
            if ( conf_lines.empty() )
                return false;
            int num_at_cur_level = 0;
            std::vector<GateId> expand_list;
            expand_list.reserve( conf_lines.size() );
            for ( GateId g : conf_lines )
            {
                if ( decision_level[g] == cur_level )
                {
                    num_at_cur_level++;
                    if ( !source[g].empty() )
                        expand_list.push_back( g );
                }
            }
            if ( num_at_cur_level == 1 )
                break;
            if ( expand_list.empty() )
                break;
            ++m_expand_cur_stamp;
            if ( m_expand_cur_stamp == 0 )
            {
                std::fill( m_expand_stamp.begin(), m_expand_stamp.end(), 0 );
                m_expand_cur_stamp = 1;
            }
            for ( GateId g : expand_list )
                m_expand_stamp[g] = m_expand_cur_stamp;
            for ( GateId g : expand_list )
                for ( GateId src : source[g] )
                    if ( !is_marked( src ) )
                    {
                        mark( src );
                        conf_lines.push_back( src );
                    }
            conf_lines.erase( std::remove_if( conf_lines.begin(), conf_lines.end(),
                                              [&]( GateId x ) { return m_expand_stamp[x] == m_expand_cur_stamp; } ),
                              conf_lines.end() );
        } while ( true );
        size_t i = 0;
        while ( i < conf_lines.size() )
        {
            if ( decision_level[conf_lines[i]] == 0 )
                conf_lines.erase( conf_lines.begin() + i );
            else
                i++;
        }
        if ( conf_lines.empty() )
            return false;
        if ( conf_lines.size() == 1 )
        {
            GateId uip = conf_lines[0];
            int uip_val = 1 - m_values[uip];
            backtrack( 0 );
            assign_node( uip, uip_val );
            conf_lines.clear();
            if ( !BCP( uip ) )
            {
                if ( !conflict() )
                    return false;
            }
            return true;
        }
        for ( GateId v : conf_lines )
            cone_mark[v]++;
        std::vector<bool> learn_watch;
        learn_watch.reserve( conf_lines.size() );
        for ( const auto& g : conf_lines )
            learn_watch.push_back( m_values[g] == 1 );
        GateId learn_gate = m_ntk.create_or_learning_gate( conf_lines, learn_watch, ii_table, learn_watch_vals,
                                                           learn_watch_points, &m_ii_push_log );
        count_statistic( &solver_statistics::learned );
        size_t new_size = m_ntk.get_gates().size();
        if ( m_values.size() < new_size )
        {
            m_values.resize( new_size, false );
            m_assigned.resize( new_size, false );
            decision_level.resize( new_size, -1 );
            source.resize( new_size );
            cone_mark.resize( new_size );
            m_inq_stamp.resize( new_size, 0 );
            m_seen_stamp.resize( new_size, 0 );
            m_expand_stamp.resize( new_size, 0 );
        }
        m_assigned[learn_gate] = true;
        m_values[learn_gate] = true;
        decision_level[learn_gate] = 0;
        source[learn_gate].clear();
        cone_mark[learn_gate] = 1;
        GateId uip = INVALID_GATE;
        int top_level = -1;
        for ( GateId g : conf_lines )
        {
            int lvl = decision_level[g];
            if ( lvl > top_level )
            {
                top_level = lvl;
                uip = g;
            }
        }
        int second_level = -1;
        for ( GateId g : conf_lines )
        {
            if ( g == uip )
                continue;
            int lvl = decision_level[g];
            if ( lvl > second_level )
                second_level = lvl;
        }
        int uip_val = !m_values[uip];
        backtrack( second_level );
        auto& src_uip = source[uip];
        src_uip.clear();
        for ( GateId g : conf_lines )
        {
            if ( g == uip )
                continue;
            src_uip.push_back( g );
        }
        assign_node( uip, uip_val );
        conf_lines.clear();
        if ( !BCP( uip ) )
        {
            if ( !conflict() )
                return false;
        }
        return true;
    }

    bool cdcl_search( std::vector<bool>& input_vals )
    {
        scoped_solver_timer timer( timing_phase::cdcl_search );
        conf_lines.clear();
        while ( true )
        {
            clean_jnodes( mdi.back().j_nodes );
            if ( mdi.back().j_nodes.empty() )
            {
                for ( GateId pi : m_ntk.get_inputs() )
                {
                    if ( m_assigned[pi] )
                        input_vals[pi - 1] = m_values[pi];
                    else
                        input_vals[pi - 1] = 0;
                }
                return true;
            }
            GateId gate = pick_from_j_node();
            cur_level++;
            count_statistic( &solver_statistics::decisions );
            DecInfor newframe;
            newframe.dec_line = gate;
            newframe.trail_start_index = trail_node.size();
            newframe.j_nodes = mdi.back().j_nodes;
            mdi.push_back( std::move( newframe ) );
            assign_node( gate, false );
            if ( !BCP( gate ) )
            {
                if ( !conflict() )
                    return false;
            }
        }
    }

    bool solve( std::vector<bool>& solution, size_t po_index, bool po_val )
    {
        scoped_solver_timer timer( timing_phase::solve );
        m_original_gate_size = m_ntk.get_gates().size();
        solution.resize( m_ntk.get_inputs().size() );

        if ( !po_first_single( po_index, po_val ) )
            return false;

        return cdcl_search( solution );
    }
};

// Solve each output separately and report the result.
inline void solve_sweep( aig_sweep_solver& solver, size_t num_pos )
{
    for ( size_t i = 0; i < num_pos; ++i )
    {
        {
            scoped_solver_timer timer( timing_phase::sweep_cone );
            solver.clear_cone_mark();
            solver.enable_cone_mode();
            solver.mark_cone_from_po( i );
        }
        std::vector<bool> solution;

        bool sat = solver.solve( solution, i, true );

        std::cout << "output" << i << ": ";
        if ( sat )
        {
            std::cout << "sat ";
            for ( size_t j = 0; j < solution.size(); ++j )
            {
                std::cout << ( solution[j] ? "1" : "0" );
            }
            solver.reset();
        }
        else
        {
            std::cout << "unsat";
            solver.reset();
            solver.disable_cone_mode();
            solver.assign_po0_and_propagate( i );
            solver.enable_cone_mode();
        }
        std::cout << std::endl;
    }
    solver.disable_cone_mode();
}

} // namespace cirsat

#endif // CIRSAT_AIG_SWEEPER_HPP
