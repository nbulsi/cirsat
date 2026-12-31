#ifndef CIRSAT_AAG_SOLVER_H
#define CIRSAT_AAG_SOLVER_H

#include "aag_aig.h"
#include <ctime>
#include <set>
#include <utility>

namespace AAG {
constexpr uint32_t HAVE_NO_LEVEL = 0xffffffff;
struct solver_parameter {
    uint32_t conflict_num = 100000;
};

enum class Stats { SAT, UNSAT, BCPSAT, BCPCON, UNKNOWN };

struct GateInfo {
    // Values 0 and 1 are assigned. Value 2 is unassigned.
    uint8_t m_val = 2;
    uint32_t m_level = HAVE_NO_LEVEL;
    uint32_t m_active_value = 0;
    // Antecedents of the current assignment.
    std::vector<GateId> m_source;

    // For an AND, store the output first, then the two inputs.
    std::vector<uint32_t> m_pins;
    // Values that falsify the corresponding literals.
    std::vector<uint8_t> m_watch_value;
    std::vector<bool> m_watch_points;
};

class solver
{
  public:
    using jnodes = std::set<GateId>;

  public:
    solver() = delete;
    solver( const AigGraph& graph, solver_parameter par = {} );
    Stats run( int& ConfLimit, int& Verbose );
    void ShowResult( const AigGraph& graph, Stats, int& );
    // Unit implications from original gates.
    uint64_t indir_total = 0;
    uint64_t indir_mismatch = 0;

  public:
    struct DecInfor {
        uint32_t dec_line;
        std::vector<uint32_t> assigned_in_level;
        jnodes j_nodes;
    };

  private:
    Stats BCP();
    Stats ConflictAnalysisAndBacktrack();
    Stats ForwardDirectImplication( const GateId& n, std::vector<uint32_t>& bcp_vec );
    Stats BackwardDirectImplication( const GateId& n, std::vector<uint32_t>& bcp_vec );
    uint8_t IndirectImplication( std::vector<uint32_t>& watch_list, const int& n, std::vector<uint32_t>& bcp_vec,
                                 const int idx );
    uint8_t LIndirectImplication( std::vector<uint32_t>& watch_list, const int& n, std::vector<uint32_t>& bcp_vec,
                                  const int idx );
    uint32_t FindDecisionTarget();
    void UpdateLearntGate( const uint32_t trace_line );
    void UpdateActive();
    void CancelAssignment( const uint32_t dec_level );

  private:
    void AddNodeToJf( const GateId& n, const int DevLev );
    void DeleteNodeToJf( const GateId& n, const int DevLev );

  private:
    const AigGraph& m_graph;
    uint32_t m_gates_num;

    solver_parameter m_par;
    std::vector<GateInfo> m_val_info;
    std::vector<DecInfor> mdi;

    // Indexed by triggering value and gate ID.
    std::array<std::vector<std::vector<uint32_t>>, 2> m_watch_list;
    // Implications from an output to its inputs.
    std::vector<std::array<uint32_t, 5>> mf_dimp;
    // Implications from an input to its fanouts.
    std::vector<std::array<std::vector<std::pair<uint32_t, uint8_t>>, 2>> mb_dimp;
    std::vector<GateId> m_conf_lines;

    uint32_t m_confict_nums = 0;
    uint32_t m_decision_nums = 0;
    uint32_t m_cur_level = 0;

    clock_t bcp_time = 0, solve_time = 0, conflict_time = 0;
};
} // namespace AAG

#endif
