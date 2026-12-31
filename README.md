# cirsat
A circuit-based Boolean satisfiability (SAT) solver
[Read the full documentation.](https://cirsat-tool.readthedocs.io/en/latest/)

Typical SAT solvers are based on conjunctive normal form (CNF) descriptions.
Given a circuit represented by a directed acyclic graph (DAG), such as
AND-Inverter Graph (AIG) and Boolean chains, *cirsat* is based on DAG-based
logic networks instead of CNF-based formats. The main motivation is to boost
electronic design automation (EDA), especially for applications in logic synthesis.

## Building from Source

```bash
# Clone the repository
git clone https://github.com/nbulsi/cirsat.git

# Enter the project directory
cd cirsat

# Create and enter build directory
mkdir build
cd build

# Configure and build
cmake ..
make

# Enable test
cmake -DBUILD_TESTING=ON ..
make
```

## Tests and benchmarks

Run these commands from the repository root with CMake 3.13 or newer,
a C++17 compiler and Python 3.6 or newer. The benchmark runner uses Linux.

```sh
make test       # Build and run the bundled tests
make bench      # Compare CirSAT with the baseline on 32 regular cases and 4 challenges
make compare    # Compare 402 cases with the baseline, MiniSat, CaDiCaL and Kissat
```

`make test` runs the C++ unit tests, five command-line checks and the
Python regression tests. All its inputs are in the repository. To use a
separate build directory, run `make test BUILD_DIR=build/tests`. If you
enabled testing using the CMake commands above, run
`ctest --output-on-failure` from the build directory.

The repository includes [402 single-output AIGs](regression/benchmarks/)
from MCNC, ISCAS85, EPFL and LEC. A fresh checkout can run both benchmark
targets. `make bench` uses a [36-case subset](regression/suites/bench.tsv)
of the full suite. See the [regression guide](regression/README.md) for
input provenance and report details.

On Linux x86-64 the runner uses the
[bundled solvers and converter](regression/bin/README.md). The default
baseline is the 2026-11-19 CirSAT build from before blocker optimization,
with only the constant-false output fix applied.

With Unix Makefiles, `make bench` and `make compare` also work inside
the configured build directory. Use `make bench REPEAT=3` for medians or
`make compare JOBS=1` for serial timing. The latest reports are in
`build/results/latest-bench/` and `build/results/latest-compare/`.
Start with `summary.csv`, then use `comparison.csv` for individual
circuits and `statistics.csv` for CirSAT search counters.

## Solving circuits

Run these commands from the repository root after building.

```bash
build/cirsat solve benchmarks/aiger/SAT/c17.aiger --verbose --limit 100
build/cirsat solve benchmarks/aiger/UNSAT/ISCAS85/c17_miter.aiger -v --stats
build/cirsat solve benchmarks/aiger/SAT/c17.aiger --sweep
```

`solve` reads combinational AIGER files. Binary AIGER and ASCII AAG with
consecutive, topologically ordered gates are supported. The default CDCL
solver looks for a single input assignment that makes **all** primary
outputs true. It selects a gate by activity and uses votes from its active
parents to choose a value. Learned clauses are stored separately from the
original circuit.

- `--verbose` prints a satisfying assignment, when available, and lists
  maximum fanout-free cones (MFFCs). `--limit N` bounds each MFFC traversal.
- `-v` after the file prints total and solve times. `--time` adds phase timings.
- `--stats` reports search counters. `--check-frontier` and `--bcp-detail`
  enable additional diagnostics for regular solving.
- `--sweep` checks each output independently. Its assignments can differ
  from one output to the next.

The separate legacy command `build/cirsat aag FILE.aag [-C N] [-v]` checks
the first output of an ASCII circuit. It expects at least one AND gate
and no constant literals. Use `-C N` to set its conflict limit.
