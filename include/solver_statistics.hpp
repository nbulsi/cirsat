#ifndef CIRSAT_SOLVER_STATISTICS_HPP
#define CIRSAT_SOLVER_STATISTICS_HPP

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>

namespace cirsat {

struct solver_statistics {
    std::uint64_t conflicts = 0;
    std::uint64_t decisions = 0;
    std::uint64_t propagations = 0;
    std::uint64_t learned = 0;
    std::uint64_t restarts = 0;
    // Successful analyses, including unit learns, excluding terminal root conflicts.
    std::uint64_t analyses = 0, learned_literals = 0, jump_levels = 0;
    std::uint64_t unit_learns = 0, binary_learns = 0;
};

struct statistics_options {
    bool timing = false;
    bool bcp_detail = false;
    bool all = false, conflicts = false, decisions = false;
    bool propagations = false, learned = false, restarts = false;

    bool parse( const std::string& option )
    {
        if ( option == "--timing" || option == "--time" )
            timing = true;
        else if ( option == "--bcp-detail" )
            bcp_detail = true;
        else if ( option == "--stats" )
            all = true;
        else if ( option == "--conflicts" )
            conflicts = true;
        else if ( option == "--decisions" )
            decisions = true;
        else if ( option == "--propagations" )
            propagations = true;
        else if ( option == "--learned" )
            learned = true;
        else if ( option == "--restarts" )
            restarts = true;
        else
            return false;
        return true;
    }

    bool enabled() const
    {
        return all || conflicts || decisions || propagations || learned || restarts;
    }
};

// Collect statistics across all outputs of a sweep.
inline thread_local solver_statistics* active_statistics = nullptr;

inline void count_statistic( std::uint64_t solver_statistics::* counter )
{
    if ( active_statistics )
        ++( active_statistics->*counter );
}

inline void record_analysis( std::size_t length, int jump )
{
    if ( auto* stats = active_statistics )
    {
        ++stats->analyses;
        stats->learned_literals += length;
        stats->jump_levels += jump;
        stats->unit_learns += length == 1;
        stats->binary_learns += length == 2;
    }
}

struct bcp_statistics {
    std::uint64_t di_edges = 0;
    std::uint64_t and_watchers = 0;
    std::uint64_t learned_watchers = 0;
    std::uint64_t learned_blocker_hits = 0;
    std::uint64_t stale_and_watchers = 0;
    std::uint64_t stale_learned_watchers = 0;
    std::uint64_t learned_fanins = 0;
    std::uint64_t learned_trigger_fanins = 0;
    std::uint64_t interrupted_compactions = 0;
    std::uint64_t learned_reason_refs = 0;
    std::uint64_t learned_reason_copies_avoided = 0;
    std::uint64_t learned_reason_fanins_read = 0;
};

inline thread_local bcp_statistics* active_bcp_statistics = nullptr;

enum class timing_phase {
    aiger_parse,
    solver_setup,
    implication_tables,
    solve,
    output_init,
    cdcl_search,
    propagation,
    conflict,
    backtrack,
    restart,
    sweep_cone,
    sweep_reset,
    resolution,
    count
};

using timing_clock = std::chrono::steady_clock;
struct timing_sample {
    timing_clock::duration inclusive{};
    timing_clock::duration exclusive{};
    std::uint64_t calls = 0;
};

using timing_totals = std::array<timing_sample, static_cast<std::size_t>( timing_phase::count )>;
inline thread_local timing_totals* active_timings = nullptr;

class scoped_solver_timer
{
    inline static thread_local scoped_solver_timer* current = nullptr;
    timing_sample* sample = nullptr;
    scoped_solver_timer* parent = nullptr;
    timing_clock::time_point start;
    timing_clock::duration children{};

  public:
    explicit scoped_solver_timer( timing_phase phase )
    {
        if ( !active_timings )
            return;
        sample = &( *active_timings )[static_cast<std::size_t>( phase )];
        parent = current;
        current = this;
        start = timing_clock::now();
    }

    scoped_solver_timer( const scoped_solver_timer& ) = delete;
    scoped_solver_timer& operator=( const scoped_solver_timer& ) = delete;

    ~scoped_solver_timer()
    {
        if ( !sample )
            return;
        const auto elapsed = timing_clock::now() - start;
        current = parent;
        if ( parent )
            parent->children += elapsed;
        // Recursive conflict handling contributes once to the inclusive total.
        auto ancestor = parent;
        while ( ancestor && ancestor->sample != sample )
            ancestor = ancestor->parent;
        if ( !ancestor )
            sample->inclusive += elapsed;
        sample->exclusive += elapsed - children;
        ++sample->calls;
    }
};

class statistics_report
{
    statistics_options options;
    solver_statistics totals;
    solver_statistics* previous;
    timing_totals timings{};
    timing_totals* previous_timings;
    bcp_statistics bcp;
    bcp_statistics* previous_bcp;

  public:
    explicit statistics_report( const statistics_options& selected )
        : options( selected ), previous( active_statistics ), previous_timings( active_timings ),
          previous_bcp( active_bcp_statistics )
    {
        active_bcp_statistics = options.bcp_detail ? &bcp : nullptr;
        active_timings = options.timing ? &timings : nullptr;
        active_statistics = options.enabled() ? &totals : nullptr;
    }
    statistics_report( const statistics_report& ) = delete;
    statistics_report& operator=( const statistics_report& ) = delete;
    ~statistics_report()
    {
        active_statistics = previous;
        active_timings = previous_timings;
        active_bcp_statistics = previous_bcp;
        if ( options.bcp_detail )
        {
            std::cout << "c BCP DI edges visited           : " << bcp.di_edges << '\n'
                      << "c BCP AND watchers visited       : " << bcp.and_watchers << '\n'
                      << "c BCP learned watchers visited   : " << bcp.learned_watchers << '\n'
                      << "c BCP learned blocker hits       : " << bcp.learned_blocker_hits << '\n'
                      << "c BCP stale AND watchers         : " << bcp.stale_and_watchers << '\n'
                      << "c BCP stale learned watchers     : " << bcp.stale_learned_watchers << '\n'
                      << "c BCP learned fanin visits        : " << bcp.learned_fanins << '\n'
                      << "c BCP learned trigger fanin visits: " << bcp.learned_trigger_fanins << '\n'
                      << "c learned reason references       : " << bcp.learned_reason_refs << '\n'
                      << "c learned reason copies avoided   : " << bcp.learned_reason_copies_avoided << '\n'
                      << "c learned reason fanins expanded  : " << bcp.learned_reason_fanins_read << '\n'
                      << "c BCP interrupted compactions    : " << bcp.interrupted_compactions << '\n';
        }
        if ( options.timing )
        {
            constexpr std::array<const char*, static_cast<std::size_t>( timing_phase::count )> names{
                { "AIGER parse", "solver setup", "DI + II tables and watchers", "solver inference",
                  "output initialization", "CDCL search", "BCP propagation", "conflict analysis and learning",
                  "backtracking", "restarts", "sweep cone marking", "sweep reset", "conflict resolution" } };
            std::cout << "c timing phase | total us | self us | calls\n";
            for ( std::size_t i = 0; i < timings.size(); ++i )
            {
                const auto& sample = timings[i];
                using microseconds = std::chrono::microseconds;
                std::cout << "c " << names[i] << " | "
                          << std::chrono::duration_cast<microseconds>( sample.inclusive ).count() << " | "
                          << std::chrono::duration_cast<microseconds>( sample.exclusive ).count() << " | "
                          << sample.calls << '\n';
            }
        }
        if ( options.all )
        {
            std::cout << "c analyses           : " << totals.analyses << '\n'
                      << "c learned literals   : " << totals.learned_literals << '\n'
                      << "c jump levels        : " << totals.jump_levels << '\n'
                      << "c unit learns        : " << totals.unit_learns << '\n'
                      << "c binary learns      : " << totals.binary_learns << '\n';
        }
        if ( options.all || options.conflicts )
            std::cout << "c conflicts          : " << totals.conflicts << '\n';
        if ( options.all || options.decisions )
            std::cout << "c decisions          : " << totals.decisions << '\n';
        if ( options.all || options.propagations )
            std::cout << "c propagation steps  : " << totals.propagations << '\n';
        if ( options.all || options.learned )
            std::cout << "c learned gates      : " << totals.learned << '\n';
        if ( options.all || options.restarts )
            std::cout << "c restarts           : " << totals.restarts << '\n';
    }
};

} // namespace cirsat
#endif
