# Benchmark selection

[bench.tsv](bench.tsv) selects 36 distinct nonconstant inputs from
[compare.tsv](compare.tsv). The IDs address `regression/benchmarks/<id>.aig` in the
working tree. The `source` column is relative to the original benchmark collection.

| Family | Regular | Challenge | Full |
| --- | ---: | ---: | ---: |
| MCNC | 7 | 0 | 219 |
| ISCAS85 | 4 | 0 | 11 |
| EPFL | 9 | 1 | 20 |
| LEC | 12 | 3 | 152 |
| Total | 32 | 4 | 402 |

The regular group includes 8 SAT and 24 UNSAT inputs. Seven are arithmetic,
seven belong to EPFL random/control and 18 cover other logic and verification
tasks. EPFL random/control refers to the published circuit family. All
timed cases come from the existing collections.

| Regular cases | Small | Medium | Large |
| --- | ---: | ---: | ---: |
| Final AIG AND count | < 1,000 | 1,000 to 9,999 | 10,000 or more |
| Count | 8 | 18 | 6 |

Difficulty uses the original CirSAT median from three completed six-second
runs in the original experiment report `cirsat_trial/results.csv`. There are 10 easy cases below
0.1 s, 14 medium cases from 0.1 s to below 1 s and 8 hard cases from 1 s
to below 6 s. These historical labels stay fixed when the solver changes.

The four challenges timed out at six seconds and finished in a separate
30-second run. The reference time comes from `original_30s` in the trial
results or `focus30_cases.jsonl` for EPFL bar. One is SAT and three are
UNSAT. The benchmark keeps the same six-second limit for every case.
Challenge timeouts are expected on the frozen version. Check changes in
solved cases independently of the regular timing comparison.

## Full comparison

The manifest preserves the IDs, source paths, processing steps, SHA-256
digests and observed labels from the original `screen6_cases.jsonl` report.
Single-output cases use the prepared direct circuit. Multi-output designs
use a miter of the original circuit and its optimized counterpart.
The 402 rows include 60 SAT, 278 UNSAT and 64 UNKNOWN labels. A timeout
does not settle a label. Keep the historical manifest fixed across runs.

The `performance` flag follows `screen6_performance.ids`. The runner tests
all files and separately scores 393 unique nonconstant circuits. Six
constant outputs and three additional repeated bodies are excluded from
this score. The body digest ignores AIG symbol and comment differences.
Family, category and size breakdowns in a full report use the 393 cases.
