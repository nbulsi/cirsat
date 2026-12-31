#include "aag_solver.h"
#include <algorithm>
#include <iostream>
#include <unordered_map>

namespace AAG {
solver::solver( const AigGraph& graph, solver_parameter par ) : m_graph( graph ), m_par( par )
{
    uint32_t inputs_num = m_graph.get_inputs().size();
    m_gates_num = m_graph.get_gates().size();
    m_val_info.resize( m_gates_num );
    mf_dimp.resize( m_gates_num );
    mb_dimp.resize( m_gates_num );
    m_watch_list[0].resize( m_gates_num );
    m_watch_list[1].resize( m_gates_num );
    // Primary inputs come first in the graph. Their initial activity is their fanout.
    for ( uint32_t i = 0; i < inputs_num; i++ )
    {
        m_val_info[i].m_active_value = m_graph.get_gate( i ).get_outputs().size();
    }
    // Internal gates also receive credit for their two fanins.
    for ( uint32_t i = inputs_num; i < m_gates_num; i++ )
    {
        const Gate& gate = m_graph.get_gate( i );
        const auto inputs = m_graph.get_gate( i ).get_inputs();
        uint32_t input1 = inputs[0] / 2;
        uint32_t input2 = inputs[1] / 2;

        m_val_info[i].m_active_value = m_graph.get_gate( i ).get_outputs().size() + 2;

        // An AND forbids output 0 with both inputs 1. Adjust these values for inverted edges.
        m_val_info[i].m_pins.resize( 3 );
        m_val_info[i].m_watch_value.resize( 3 );
        m_val_info[i].m_watch_points.resize( 3, true );
        m_val_info[i].m_pins[1] = input1;
        m_val_info[i].m_watch_value[1] = 1 - gate.get_inputs()[0] % 2;
        m_val_info[i].m_pins[2] = input2;
        m_val_info[i].m_watch_value[2] = 1 - gate.get_inputs()[1] % 2;
        if ( gate.is_output() && gate.get_outputs()[0] == HAVE_INV )
            m_val_info[i].m_watch_value[0] = 1;
        else
            m_val_info[i].m_watch_value[0] = 0;
        m_val_info[i].m_pins[0] = i;
        // Initially watch the output and the first input.
        m_val_info[i].m_watch_points[2] = false;
        m_watch_list[m_val_info[i].m_watch_value[0]][i].push_back( gate.get_id() );
        m_watch_list[m_val_info[i].m_watch_value[1]][input1].push_back( gate.get_id() );
        // An asserted AND forces both inputs. A false input forces the output low.
        uint8_t watch_val0 = m_val_info[i].m_watch_value[0];
        uint8_t watch_val1 = m_val_info[i].m_watch_value[1];
        uint8_t watch_val2 = m_val_info[i].m_watch_value[2];
        mf_dimp[i][0] = 1 - watch_val0;
        mf_dimp[i][1] = input1;
        mf_dimp[i][2] = watch_val1;
        mf_dimp[i][3] = input2;
        mf_dimp[i][4] = watch_val2;
        mb_dimp[input1][1 - watch_val1].emplace_back( i, watch_val0 );
        mb_dimp[input2][1 - watch_val2].emplace_back( i, watch_val0 );
    }
}

void solver::ShowResult( const AigGraph& graph, Stats run_result, int& Verbose )
{

    if ( run_result == Stats::SAT )
    {
        std::cout << "SATISFIABLE" << std::endl;
    }
    else if ( run_result == Stats::UNSAT )
    {
        std::cout << "UNSATISFIABLE" << std::endl;
    }
    else
    {
        std::cout << "UNKNOWN" << std::endl;
    }
    std::cout << "CPU time: " << 1.0 * ( solve_time ) / 1000 << "  ms" << std::endl;
    std::cout << "BCP time: " << 1.0 * ( bcp_time ) / 1000 << "  ms" << std::endl;
    std::cout << "ConflictAnalyze time: " << 1.0 * ( conflict_time ) / 1000 << "  ms" << std::endl;
    std::cout << "PIs: " << m_graph.get_inputs().size() << std::endl;
    std::cout << "Gates: " << m_graph.get_gates().size() << std::endl;
    std::cout << "decisions: " << m_decision_nums << std::endl;
    std::cout << "conficts: " << m_confict_nums << std::endl;
    std::cout << "IndirectImplication single-X assigns: " << indir_total << " mismatches: " << indir_mismatch
              << " ratio: " << ( indir_total ? (double)indir_mismatch / (double)indir_total : 0.0 ) << std::endl;

    if ( Verbose == 1 )
    {
        std::cout << "============================[ Problem Statistics ]=====================================" << "\n";
        std::cout << "|   " << "BCP time: " << 1.0 * ( bcp_time ) / 1000
                  << "  ms                                       "
                  << "\n";
        std::cout << "|   " << "ConflictAnalyze time: " << 1.0 * ( conflict_time ) / 1000
                  << "  ms                      "
                  << "\n";
        std::cout << "|   " << "PIs: " << m_graph.get_inputs().size() << "                                         "
                  << "\n";
        std::cout << "|   " << "Gates: " << m_graph.get_gates().size() << "                                       "
                  << "\n";
        std::cout << "|   ";
        for ( int i = 0; i < m_graph.get_inputs().size(); i++ )
        {
            if ( i % 8 == 0 && i != 0 )
            {
                std::cout << "  " << std::endl;
                std::cout << "|   ";
            }
            std::cout << "pi" << m_graph.get_inputs()[i] << " = " << int( m_val_info[m_graph.get_inputs()[i]].m_val )
                      << "; ";
        }

        std::cout << std::endl;
        std::cout << "======================================================================================="
                  << std::endl;
    }
}

Stats solver::run( int& ConfLimit, int& Verbose )
{
    clock_t begin, end, bcp_begin, bcp_end, conflict_begin, confict_end;
    begin = clock();
    m_par.conflict_num = ConfLimit;
    // Use the first primary output as the root and require it to be true.
    const GateId root = m_graph.get_outputs()[0];
    m_val_info[root].m_val = 1;
    m_val_info[root].m_level = 0;

    mdi.emplace_back();
    mdi[0].dec_line = root;
    AddNodeToJf( root, 0 );
    mdi[0].assigned_in_level.push_back( root );

    Stats result;
    bcp_begin = clock();
    result = BCP();
    bcp_end = clock();
    bcp_time += ( bcp_end - bcp_begin );
    // A conflict before any decision proves unsatisfiability.
    if ( result == Stats::BCPCON )
    {
        end = clock();
        solve_time = ( end - begin );
        ShowResult( m_graph, Stats::UNSAT, Verbose );
        return Stats::UNSAT;
    }

    while ( 1 )
    {
        uint32_t Dec = FindDecisionTarget();

        // An empty justification frontier ends the search.
        if ( Dec == 0xffffffff )
        {
            end = clock();
            solve_time = ( end - begin );
            ShowResult( m_graph, Stats::SAT, Verbose );
            return Stats::SAT;
        }
        while ( 1 )
        {
            bcp_begin = clock();
            result = BCP();
            bcp_end = clock();
            bcp_time += ( bcp_end - bcp_begin );
            if ( result == Stats::BCPSAT )
            {
                break;
            }
            else
            {
                conflict_begin = clock();
                result = ConflictAnalysisAndBacktrack();
                confict_end = clock();
                conflict_time += ( confict_end - conflict_begin );
                if ( result == Stats::UNSAT )
                {
                    end = clock();
                    solve_time = ( end - begin );
                    ShowResult( m_graph, result, Verbose );
                    return Stats::UNSAT;
                }
                if ( result == Stats::UNKNOWN )
                {
                    end = clock();
                    solve_time = ( end - begin );
                    ShowResult( m_graph, result, Verbose );
                    return Stats::UNKNOWN;
                }
            }
        }
    }
    return Stats::UNKNOWN;
}

Stats solver::BCP()
{
    m_decision_nums++;
    // Direct and watched implications consume the same growing assignment trail.
    std::vector<uint32_t>& bcp_vec = mdi.back().assigned_in_level;
    uint32_t dir = bcp_vec.size() - 1, indir = dir;
    Stats result;
    while ( dir < bcp_vec.size() || indir < bcp_vec.size() )
    {
        while ( dir < bcp_vec.size() )
        {
            const GateId g = bcp_vec[dir];
            result = ForwardDirectImplication( g, bcp_vec );
            if ( result == Stats::BCPCON )
            {
                return Stats::BCPCON;
            }
            result = BackwardDirectImplication( g, bcp_vec );
            if ( result == Stats::BCPCON )
            {
                return Stats::BCPCON;
            }
            dir++;
        }
        while ( indir < bcp_vec.size() )
        {
            auto& watch_list = m_watch_list[m_val_info[bcp_vec[indir]].m_val][bcp_vec[indir]];
            uint8_t res = 1;
            for ( int i = 0; i < watch_list.size(); )
            {
                const GateId cur = watch_list[i];
                if ( cur < m_gates_num )
                    res = IndirectImplication( watch_list, i, bcp_vec, indir );
                else
                    res = LIndirectImplication( watch_list, i, bcp_vec, indir );

                // The return code tells the caller how the watch list changed.
                if ( res == 0 )
                    return Stats::BCPCON;
                else if ( res == 1 )
                    i++;
                // A moved watch leaves another entry at the current index.
                else if ( res == 3 )
                    continue;
                else
                    break;
            }
            // Process the new assignment before resuming this watch list.
            if ( res == 2 )
                break;
            else
                indir++;
        }
    }
    return Stats::BCPSAT;
}

Stats solver::ForwardDirectImplication( const GateId& n, std::vector<uint32_t>& bcp_vec )
{
    // An asserted AND determines both inputs, including the polarity of each edge.
    if ( m_val_info[n].m_val != mf_dimp[n][0] || n < m_graph.get_inputs().size() )
        return Stats::BCPSAT;
    const std::array<uint32_t, 5u>& temp = mf_dimp[n];
    DeleteNodeToJf( n, m_cur_level );
    if ( m_val_info[temp[1]].m_val == 2 )
    {
        AddNodeToJf( temp[1], m_cur_level );
        m_val_info[temp[1]].m_val = temp[2];
        m_val_info[temp[1]].m_level = m_cur_level;
        m_val_info[temp[1]].m_source.push_back( n );
        bcp_vec.push_back( temp[1] );
    }
    else if ( m_val_info[temp[1]].m_val == temp[2] )
    {
    }
    else
    {
        m_conf_lines = m_val_info[n].m_source;
        m_conf_lines.push_back( temp[1] );
        return Stats::BCPCON;
    }

    if ( m_val_info[temp[3]].m_val == 2 )
    {
        AddNodeToJf( temp[3], m_cur_level );
        m_val_info[temp[3]].m_val = temp[4];
        m_val_info[temp[3]].m_level = m_cur_level;
        m_val_info[temp[3]].m_source.push_back( n );
        bcp_vec.push_back( temp[3] );
    }
    else if ( m_val_info[temp[3]].m_val == temp[4] )
    {
    }
    else
    {
        m_conf_lines = m_val_info[n].m_source;
        m_conf_lines.push_back( temp[3] );
        return Stats::BCPCON;
    }
    return Stats::BCPSAT;
}

Stats solver::BackwardDirectImplication( const GateId& n, std::vector<uint32_t>& bcp_vec )
{
    // Follow fanout edges for which this assignment determines the output.
    uint8_t this_val = m_val_info[n].m_val;
    const std::vector<std::pair<uint32_t, uint8_t>>& temp = mb_dimp[n][this_val];
    for ( const auto& t : temp )
    {
        if ( m_val_info[t.first].m_val == 2 )
        {
            m_val_info[t.first].m_val = t.second;
            m_val_info[t.first].m_level = m_cur_level;
            m_val_info[t.first].m_source.push_back( n );
            bcp_vec.push_back( t.first );
            continue;
        }
        // The known input now justifies the output, so it can leave the frontier.
        else if ( m_val_info[t.first].m_val == t.second )
        {
            DeleteNodeToJf( t.first, m_cur_level );
        }
        else
        {
            m_conf_lines = m_val_info[n].m_source;
            m_conf_lines.push_back( t.first );
            return Stats::BCPCON;
        }
    }
    return Stats::BCPSAT;
}

uint8_t solver::IndirectImplication( std::vector<uint32_t>& watch_list, const int& cur, std::vector<uint32_t>& bcp_vec,
                                     const int indir )
{
    // A pin outside its forbidden value satisfies this constraint immediately.
    const GateId cur_gate = watch_list[cur];
    GateInfo& cur_gate_info = m_val_info[cur_gate];

    const auto& lines = cur_gate_info.m_pins;
    const auto& wv = cur_gate_info.m_watch_value;

    std::vector<uint32_t> assign_info1;
    std::vector<std::pair<uint32_t, uint8_t>> assign_info2;
    for ( int i = 0; i < 3; i++ )
    {
        if ( m_val_info[lines[i]].m_val == wv[i] )
            assign_info1.push_back( lines[i] );
        else if ( m_val_info[lines[i]].m_val == 2 )
            assign_info2.emplace_back( lines[i], wv[i] );
        else
            return 1;
    }
    // All three pins match the forbidden pattern.
    if ( assign_info1.size() == 3 )
    {
        m_conf_lines = lines;
        return 0;
    }
    // The last free pin must break the forbidden pattern.
    if ( assign_info2.size() == 1 )
    {
        const auto& temp = assign_info2[0];
        indir_total++;
        const bool diff = ( ( temp.second == 0 && wv[0] == 1 ) || ( temp.second == 1 && wv[1] == 0 ) );
        if ( diff )
            indir_mismatch++;
        DeleteNodeToJf( cur_gate, m_cur_level );
        AddNodeToJf( temp.first, m_cur_level );
        m_val_info[temp.first].m_val = 1 - temp.second;
        m_val_info[temp.first].m_level = m_cur_level;
        m_val_info[temp.first].m_source = assign_info1;
        bcp_vec.push_back( temp.first );
        return 2;
    }
    // Move the triggered watch to the other unassigned pin.
    if ( assign_info2.size() == 2 )
    {
        uint32_t cur_point = bcp_vec[indir];
        watch_list.erase( watch_list.begin() + cur );
        int idx = 0;
        for ( int i = 0; i < 3; i++ )
        {
            if ( cur_gate_info.m_watch_points[i] && lines[i] == cur_point )
            {
                cur_gate_info.m_watch_points[i] = false;
                continue;
            }
            if ( !cur_gate_info.m_watch_points[i] )
            {
                cur_gate_info.m_watch_points[i] = true;
                idx = i;
            }
        }
        m_watch_list[wv[idx]][lines[idx]].push_back( cur_gate );
        return 3;
    }
    return 1;
}

uint8_t solver::LIndirectImplication( std::vector<uint32_t>& watch_list, const int& cur, std::vector<uint32_t>& bcp_vec,
                                      const int indir )
{
    // For a learned clause, each watch value is the value that falsifies its literal.
    const GateId cur_gate = watch_list[cur];
    GateInfo& cur_gate_info = m_val_info[cur_gate];

    const auto& lines = cur_gate_info.m_pins;
    const auto& wv = cur_gate_info.m_watch_value;
    auto& points = cur_gate_info.m_watch_points;
    std::array<std::vector<uint32_t>, 2u> assign_info;
    for ( int i = 0; i < lines.size(); i++ )
    {
        if ( m_val_info[lines[i]].m_val == wv[i] )
            assign_info[0].push_back( i );
        else if ( m_val_info[lines[i]].m_val == 2 )
            assign_info[1].push_back( i );
        else
            return 1;
    }
    // Every literal is false.
    if ( assign_info[0].size() == lines.size() )
    {
        m_conf_lines = lines;
        return 0;
    }
    // The single unassigned literal must satisfy the clause.
    if ( assign_info[1].size() == 1 )
    {
        const auto& temp = assign_info[1][0];
        const uint32_t line = lines[temp];
        AddNodeToJf( line, m_cur_level );
        m_val_info[line].m_val = 1 - wv[temp];
        m_val_info[line].m_level = m_cur_level;
        for ( const auto& t : assign_info[0] )
            m_val_info[line].m_source.push_back( lines[t] );
        bcp_vec.push_back( line );
        return 2;
    }
    // Replace watches on false literals with watches on free literals.
    if ( assign_info[1].size() > 1 )
    {
        uint32_t cur_point = bcp_vec[indir];
        watch_list.erase( watch_list.begin() + cur );
        int num = 0;

        for ( const int& t : assign_info[0] )
        {
            if ( points[t] == true && m_val_info[lines[t]].m_val == wv[t] )
            {
                num++;
                points[t] = false;
                // The triggering watch was already removed.
                if ( lines[t] == cur_point )
                    continue;
                auto& wl = m_watch_list[wv[t]][lines[t]];
                auto it = std::find( wl.begin(), wl.end(), cur_gate );
                if ( it != wl.end() )
                    wl.erase( it );
            }
        }
        int i = 0;
        while ( num )
        {
            for ( ; i < assign_info[1].size(); i++ )
            {
                int temp = assign_info[1][i];
                if ( points[temp] == false )
                {
                    num--;
                    points[temp] = true;
                    m_watch_list[wv[temp]][lines[temp]].push_back( cur_gate );
                    break;
                }
            }
        }
        return 3;
    }
    return 1;
}

uint32_t solver::FindDecisionTarget()
{
    const jnodes& jf = mdi.back().j_nodes;
    std::unordered_map<uint32_t, std::vector<uint32_t>> count;
    // Count how many frontier gates each candidate assignment can justify.
    for ( const auto& n : jf )
    {
        const GateInfo& temp = m_val_info[n];
        for ( int i = 1; i < temp.m_pins.size(); i++ )
        {
            if ( m_val_info[temp.m_pins[i]].m_val == 2 )
            {
                // Encode the gate ID in the upper bits and the proposed value in the low bit.
                uint32_t t = temp.m_pins[i] * 2 + ( 1 - temp.m_watch_value[i] );
                if ( count.find( t ) == count.end() )
                    count.emplace( t, std::vector<uint32_t>() );
                count.at( t ).push_back( n );
            }
        }
    }
    uint32_t DecLine = 0xffffffff;
    uint32_t max_act = 0;
    for ( const auto& t : count )
    {
        if ( t.second.size() > max_act )
        {
            DecLine = t.first;
            max_act = t.second.size();
        }
    }

    if ( DecLine == 0xffffffff )
        return DecLine;

    uint32_t line = DecLine / 2;
    uint8_t assign = DecLine % 2;
    m_cur_level = mdi.size();
    mdi.emplace_back();
    mdi.back().dec_line = line;
    // Keep the previous frontier intact for backtracking.
    mdi.back().j_nodes = mdi.at( mdi.size() - 2 ).j_nodes;
    AddNodeToJf( line, m_cur_level );
    mdi.back().assigned_in_level.push_back( line );
    m_val_info[line].m_val = assign;
    m_val_info[line].m_level = m_cur_level;
    return DecLine;
}

Stats solver::ConflictAnalysisAndBacktrack()
{
    m_confict_nums++;
    if ( m_confict_nums > m_par.conflict_num )
    {
        return Stats::UNKNOWN;
    }
    // Resolve current-level implications until one current-level literal remains.
    int this_level_count = 0;
    int line_decision_level;
    int trace_line = 0;
    do
    {
        this_level_count = 0;
        for ( int i = 0; i < m_conf_lines.size(); i++ )
        {
            line_decision_level = m_val_info[m_conf_lines[i]].m_level;
            // Root assignments are fixed and need no place in the learned clause.
            if ( line_decision_level == 0 )
            {
                m_conf_lines.erase( m_conf_lines.begin() + i );
                i--;
                if ( m_conf_lines.size() == 0 )
                {
                    return Stats::UNSAT;
                }
                continue;
            }
            if ( line_decision_level == m_cur_level )
            {
                this_level_count++;
            }
            if ( line_decision_level == m_cur_level && m_val_info[m_conf_lines[i]].m_source.size() != 0 )
            {
                trace_line = m_conf_lines[i];
            }
        }
        // The remaining current-level line is the unique implication point.
        if ( this_level_count == 1 )
        {
            break;
        }

        if ( m_val_info[trace_line].m_source.size() != 0 )
        {
            UpdateLearntGate( trace_line );
            if ( m_conf_lines.size() == 0 )
            {
                return Stats::UNSAT;
            }
        }
    } while ( true );

    // Remove any root assignments introduced by the last resolution step.
    for ( int i = 0; i < m_conf_lines.size(); )
    {
        if ( m_val_info[m_conf_lines[i]].m_level == 0 )
        {
            m_conf_lines.erase( m_conf_lines.begin() + i );
        }
        else
            i++;
    }

    if ( m_conf_lines.size() == 0 )
    {
        return Stats::UNSAT;
    }
    // A unit clause forces the opposite value at the root.
    if ( m_conf_lines.size() == 1 )
    {
        const uint32_t temp = m_conf_lines[0];
        uint8_t temp_val = 1 - m_val_info[temp].m_val;
        CancelAssignment( 0 );
        m_val_info[temp].m_level = 0;
        m_val_info[temp].m_val = temp_val;
        mdi[0].assigned_in_level.push_back( temp );
        AddNodeToJf( temp, 0 );
        m_conf_lines.clear();
        m_cur_level = 0;
    }
    if ( m_conf_lines.size() > 1 )
    {
        // Order the literals by decreasing decision level to determine the backjump target.
        std::vector<GateInfo>& ValInfo = m_val_info;
        std::sort( m_conf_lines.begin(), m_conf_lines.end(), [&]( const uint32_t n1, const uint32_t n2 ) -> bool {
            return ValInfo[n1].m_level > ValInfo[n2].m_level;
        } );
        // The current values form the forbidden assignment of the learned gate.
        ValInfo.emplace_back();
        GateInfo& cur = ValInfo.back();
        cur.m_val = 1;
        cur.m_level = HAVE_NO_LEVEL;
        cur.m_pins = m_conf_lines;
        for ( const auto& t : m_conf_lines )
            cur.m_watch_value.push_back( m_val_info[t].m_val );
        cur.m_watch_points.resize( m_conf_lines.size(), false );
        // For a nonbinary clause, leave the asserting literal out of the initial watch pair.
        if ( m_conf_lines.size() == 2 )
        {
            cur.m_watch_points[0] = true;
            cur.m_watch_points[1] = true;
        }
        else
        {
            cur.m_watch_points[1] = true;
            cur.m_watch_points[2] = true;
        }
        cur.m_active_value = (uint8_t)( cur.m_pins.size() + 2 );
        UpdateActive();
        const uint32_t temp = m_conf_lines[0];
        uint8_t temp_val = 1 - ValInfo[temp].m_val;

        // Backjump to the second-highest level and assert the highest-level literal.
        CancelAssignment( ValInfo.at( m_conf_lines[1] ).m_level );
        m_cur_level = mdi.size() - 1;
        mdi.back().assigned_in_level.push_back( m_conf_lines[0] );
        ValInfo[temp].m_val = temp_val;
        ValInfo[temp].m_level = m_cur_level;
        for ( int i = 1; i < m_conf_lines.size(); i++ )
        {
            // The other literals explain this assignment after the jump.
            ValInfo[temp].m_source.push_back( m_conf_lines[i] );
        }
        AddNodeToJf( m_conf_lines[0], m_cur_level );
        m_conf_lines.clear();
    }
    return Stats::BCPSAT;
}

void solver::AddNodeToJf( const GateId& n, const int DevLev )
{
    if ( n >= m_graph.get_inputs().size() )
    {
        mdi.at( DevLev ).j_nodes.insert( n );
    }
}

void solver::DeleteNodeToJf( const GateId& n, const int DevLev )
{
    mdi.at( DevLev ).j_nodes.erase( n );
}

void solver::UpdateLearntGate( const uint32_t trace_line )
{
    // Resolve the traced line with its antecedents, then remove duplicates.
    std::vector<GateId> trace_gate( m_val_info[trace_line].m_source );
    m_conf_lines.insert( m_conf_lines.end(), trace_gate.begin(), trace_gate.end() );
    for ( int i = 0; i < m_conf_lines.size(); i++ )
    {
        if ( m_conf_lines[i] == trace_line )
        {
            m_conf_lines.erase( m_conf_lines.begin() + i );
            break;
        }
    }
    std::sort( m_conf_lines.begin(), m_conf_lines.end() );
    m_conf_lines.erase( std::unique( m_conf_lines.begin(), m_conf_lines.end() ), m_conf_lines.end() );
}

void solver::CancelAssignment( const uint32_t sec_max_dec_level )
{
    // Clear assignments and reasons above the backjump level.
    for ( uint32_t i = m_cur_level; i > sec_max_dec_level; i-- )
    {
        for ( const uint32_t& t : mdi[i].assigned_in_level )
        {
            GateInfo& temp = m_val_info[t];
            temp.m_val = 2;
            temp.m_level = HAVE_NO_LEVEL;
            temp.m_source.clear();
        }
    }
    mdi.erase( mdi.begin() + sec_max_dec_level + 1, mdi.end() );
    m_cur_level = sec_max_dec_level;
}

void solver::UpdateActive()
{
    for ( const auto& t : m_conf_lines )
        m_val_info[t].m_active_value++;
}

} // namespace AAG
