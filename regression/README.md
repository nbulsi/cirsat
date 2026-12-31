# CirSAT regression guide

The runner builds the working tree in Release mode, runs CTest and checks
720 small circuits by exhaustive evaluation, both with and without frontier
verification. Only the selected benchmark inputs contribute to the timing
tables.

## Run from the repository root

~~~sh
make test
make bench
make bench REPEAT=3
make compare
make compare JOBS=1
~~~

With Unix Makefiles, `bench` and `compare` work in the CMake build
directory too, including `REPEAT` and `JOBS`. If an older build directory
lacks those targets, run `cmake -S . -B build` once from the source root.

| Target | Inputs | Solvers |
| --- | --- | --- |
| `test` | Bundled C++ and CLI tests plus Python checks of the runner | Current CirSAT |
| `bench` | [32 regular cases and 4 challenges](suites/bench.tsv) | Current CirSAT and the frozen baseline |
| `compare` | [402 cases](suites/compare.tsv) | Both CirSAT versions, MiniSat, CaDiCaL and Kissat |

The daily run defaults to one worker. The full comparison uses eight
workers, each running the solvers on a single circuit in sequence. The
runner alternates solver order and uses the same shuffled sequence for
a given round. Use `JOBS=1` on an idle machine for controlled timing.
`REPEAT` accepts 1, 3 or 5.

## Inputs and dependencies

The fixtures for `make test` are in `test/cases/` and `benchmarks/aiger/`.
A fresh build needs CMake 3.13+, a C++17 toolchain and Python 3.6+ on
Linux. The Python code uses only the standard library.

All 402 prepared single-output AIGs are included in [benchmarks/](benchmarks/).
Both targets use this collection. Each ID in [compare.tsv](suites/compare.tsv)
names an AIG relative to that directory. For example, `MCNC/parity` maps
to `regression/benchmarks/MCNC/parity.aig`. The [daily suite](suites/bench.tsv)
selects 36 of those files.

`make test` verifies every bundled AIG against its SHA-256 digest. During a
comparison, the runner also checks each temporary CNF before passing it to
the external solvers. See [selection and provenance](suites/README.md) for
the source files and how the miters were built.

### Comparison binaries

On Linux x86-64, `make compare` uses the [bundled programs](bin/README.md)
by default, even if the user INI lists installed versions. SHA-256 checks
run before a comparison. A missing or changed bundle file stops the run.
The selected paths appear at startup and in `summary.json` under `tool_paths`.
Each circuit is converted once per round. All three external solvers receive
the same temporary CNF.

Use `./regression/run compare --system-tools` to look up all four tools
in the local INI and then on PATH. Other architectures use this lookup
automatically. With `--config FILE`, entries explicitly specified in that
file override individual packaged tools. `--no-config` disables the INI
and still allows the packaged programs. Tool selection is independent
of the CirSAT baseline.

### Frozen baseline

On Linux x86-64, the default is the [corrected 2026-11-19 CirSAT
binary](bin/README.md#cirsat-baseline), from before blocker optimization.
Only constant-false output handling was fixed. The runner verifies its
SHA-256 digest. The terminal, `summary.json` and `summary.csv` identify
this version as `pre-blocker-20261119-constant-false-fix`.

An explicit `--baseline FILE`, `--base REF` or `--config FILE` containing
a baseline takes priority. Use `--no-baseline` for a current-only run.
The automatically discovered INI baseline is a fallback on platforms
without the packaged binary. Use `--config ~/.config/cirsat/regression.ini`
to select that baseline explicitly on Linux x86-64.

The runner reads `~/.config/cirsat/regression.ini`, or the corresponding
path under `$XDG_CONFIG_HOME`. Use absolute paths or paths starting with
`~/`. Omit unused entries. The baseline is never overwritten. Without
one, the current version is checked against the manifest and version
deltas are blank.

~~~ini
[paths]
baseline = /path/to/frozen/cirsat

[tools]
aigtocnf = /path/to/aigtocnf
minisat = /path/to/minisat
cadical = /path/to/cadical
kissat = /path/to/kissat
~~~

Set `baseline_sha256` under `[paths]` to pin the baseline executable.
For an explicit executable or a compatible Git revision, use the runner
directly. The Git option uses an isolated archive of that revision.

~~~sh
./regression/run bench --baseline /path/to/cirsat
./regression/run bench --base HEAD --repeat 3
./regression/run bench --no-baseline
./regression/run compare --jobs 1
~~~

The optional legacy MCNC commands remain available. `./regression/run quick`
uses 32 local inputs in `regression/cases/{SAT,UNSAT}`. The older 235-file
suite uses `./regression/run full --mcnc DIR` or the `mcnc` configuration
entry. Its files must match [mcnc.sha256](suites/mcnc.sha256).

## Read the results

Each run creates a dated directory under `build/results/`. The symlinks
`latest-bench` and `latest-compare` point to the last completed attempt of
each kind. Override `BUILD_DIR` with Make or pass `--state DIR` to the
runner to move the cache and reports.

| File | What to look for |
| --- | --- |
| `summary.csv` | One row per group and solver. Compare solved counts, timeouts, PAR-2 and time on cases both versions solved. |
| `comparison.csv` | One row per circuit with its label, solver verdicts, times, checks and gains or losses. |
| `statistics.csv` | CirSAT counters for each circuit and the baseline, with absolute and percentage changes. |
| `summary.json` | Warnings, errors, gained and lost cases, unknown results, source and executable hashes. |
| `cases.jsonl` | Every timed invocation, round, exit code, observed wall time and conversion cost. |
| `stats.jsonl` | Separate CirSAT diagnostics, model checks and detailed counters. |
| `checks.log`, `current-build.log`, `current.sha256` | Validation output, build commands and source fingerprints. |

Start with `regular` for daily timings and `challenge` for previously
timed-out circuits. For full comparisons, use `all` for coverage and
`performance` for 393 distinct nonconstant cases. The other groups break
down the same circuits by family, size or category and may overlap.

Times are seconds. Each solver invocation has a six-second limit.
External solver times include CNF conversion. PAR-2 sums the per-case
median costs, charging 12 seconds per timeout. A majority of timeouts
makes a case a timeout. Solved time uses the median of successful rounds.
Only jointly solved circuits enter `joint_time_s` and its percentage change.
Positive time changes indicate a slowdown. Blank values indicate unavailable
measurements or an undefined percentage, including a zero denominator.
Search counters are collected outside the timed pass for CirSAT only.

### Correctness and exit status

CirSAT must reproduce its verdict in a separate diagnostic invocation.
For SAT the runner evaluates the input assignment on the original AIG.
`MODEL_OK` means the assignment passed. For UNSAT, `LABEL_MATCH` denotes
agreement with the historical label and `CROSS_CHECKED` means at least
one external solver also returned UNSAT. Neither is a formal UNSAT proof.
An answer with no reference or independent confirmation can be marked
`UNCONFIRMED`. Unknown reference labels stay unchanged. Solver disagreement
on an unknown input fails the run. Timeouts never establish a verdict.

| Status | Meaning | Exit |
| --- | --- | --- |
| PASS | Checks passed. Existing benchmark timeouts may remain. | 0 |
| WARN | A solved case was lost, a timeout was intermittent, or joint runtime increased by over 5% plus 1 ms. Repeat the measurement. | 0 |
| FAIL | A build, check, solver, model or verdict failed, no cases were solved, or the required joint comparison was empty. | Nonzero |

The timing warning uses `regular` for daily runs and `performance` for
full comparisons. The legacy quick suite also fails on a current timeout.
A setup or build failure may only produce the JSON status and available logs.
