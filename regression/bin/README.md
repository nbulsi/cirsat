# Comparison binaries

The Linux x86-64 programs in this directory are the copies used by the
regression runner. They are ordinary files with their original executable
contents. They do not depend on the original solver build directories.
[SHA256SUMS](SHA256SUMS) pins the four external programs, the MiniSat
library and the CirSAT baseline.

| File | Origin | Notice |
| --- | --- | --- |
| `cirsat-baseline` | CirSAT 2026-11-19, pre-blocker, constant-false fix | [CirSAT](../../LICENSE) |
| `kissat` | [Kissat](https://github.com/arminbiere/kissat) 4.0.4, revision `8af8e56f` | [Kissat](licenses/kissat.txt) |
| `cadical` | [CaDiCaL](https://github.com/arminbiere/cadical) 2.1.3, revision `f13d7443` | [CaDiCaL](licenses/cadical.txt) |
| `minisat`, `libminisat.so.2` | [MiniSat](https://github.com/niklasso/minisat) executable and its matching library from the original comparison host. The exact source revision is unknown. | [MiniSat](licenses/minisat.txt) |
| `aigtocnf` | [AIGER](https://github.com/arminbiere/aiger) converter from the local 1.9.24 tree | [AIGER](licenses/aiger.txt) |

The programs are dynamically linked. The host needs a compatible x86-64
GNU/Linux runtime, including glibc 2.29 or newer, libstdc++, libgcc and
zlib. The runner prepends this bundle to the library search path only in
the MiniSat child process. To invoke MiniSat directly from this directory,
use `LD_LIBRARY_PATH="$PWD/linux-x86_64" ./linux-x86_64/minisat FILE.cnf`.

To check the files manually from this directory, run `sha256sum -c SHA256SUMS`.
When replacing a tool, preserve its executable mode, update the relevant
notice, record the new digest and rerun the comparison tests. A change to
the converter can also affect the CNF hashes in the case manifest.

## CirSAT baseline

The reference build is **pre-blocker-20261119-constant-false-fix**. This
is a corrected historical build. It predates learned-watch and blocker
optimizations. The original 2026-11-19 source snapshot was recovered from
`cirsat-CDCL-before-release-20261225-025403.tar.gz`. The unmodified Release
build exactly reproduced the binary saved by the historical BCP and
watch-optimization experiments. This was a working tree snapshot with
local edits, so its Git HEAD alone cannot reconstruct the reference.

The [four-line patch](pre-blocker-20261119.patch) registers literal 0
when a circuit has no AND gates and rejects a requested constant-false
output before assigning it. Search, propagation, restart and learning
strategies are unchanged. No benchmark cases or labels were altered.

| Artifact | SHA-256 |
| --- | --- |
| Original source archive | `9cf39d7c99e01122037de27684ae40d57d3a311dd8c849b49cb35cf618528a0c` |
| Rebuilt unmodified executable | `28ffc13ff128559b1c861c96331e9e61edb0b2f3b0c118f9ed7cb2d3f39387e9` |
| Corrected executable | `81d10ec93cc166587eef64f652cc45ad82930f6893ee428cc305057c137710cd` |

The build used GCC 8.3.1, GNU C++17 and CMake Release (`-O3 -DNDEBUG`).
To rebuild from a clean copy of that source snapshot, apply the patch
with `patch -p1` from the snapshot root, then use a fresh build directory.

~~~sh
cmake -S . -B build-fixed -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-fixed --target cirsat -j 3
~~~

See the [runner guide](../README.md) for alternate baselines and tool overrides.
