"""Build CirSAT and check the working tree against known answers and an optional baseline."""

import argparse
import configparser
import datetime
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

import benchmark
import binaries
from binaries import executable, sha
import circuits
import report as csv_report


ROOT = Path(__file__).resolve().parent
CONFIG = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'cirsat/regression.ini'
STATE = ROOT.parent / 'build'


def parse_args():
    parser = argparse.ArgumentParser(prog='regression/run', description=__doc__)
    parser.add_argument('suite', choices=['quick', 'full', 'bench', 'compare'], nargs='?', default='quick',
                        help='quick/full MCNC, bench (36 circuits) or compare (402 circuits plus external solvers)')
    parser.add_argument('--jobs', type=int, help='parallel circuits (default 8 for compare, 1 otherwise)')
    parser.add_argument('--compare', action='store_true', help='include MiniSat, CaDiCaL and Kissat')
    parser.add_argument('--system-tools', action='store_true',
                        help='use comparison tools from the INI file or PATH instead of the bundle')
    parser.add_argument('--repeat', type=int, default=1, choices=(1, 3, 5),
                        help='timed passes, using per-case medians')
    parser.add_argument('--state', type=Path, default=STATE, help='build and results directory')
    parser.add_argument('--source', type=Path, default=ROOT.parent, help='CirSAT checkout to build')
    parser.add_argument('--mcnc', type=Path, help='directory containing SAT/ and UNSAT/ for the full suite')
    base = parser.add_mutually_exclusive_group()
    base.add_argument('--no-baseline', action='store_true', help='run without a reference CirSAT')
    base.add_argument('--base', metavar='REF', help='compare against a Git commit, branch or tag')
    base.add_argument('--baseline', metavar='FILE', type=Path, help='compare against a CirSAT executable')
    config = parser.add_mutually_exclusive_group()
    config.add_argument('--config', type=Path, help='local INI file (default: %s)' % CONFIG)
    config.add_argument('--no-config', action='store_true', help='ignore the local INI file')
    args = parser.parse_args()
    if args.suite == 'compare':
        args.compare = True
    if args.jobs is None:
        args.jobs = 8 if args.suite == 'compare' else 1
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    return args


def settings(options):
    config = configparser.ConfigParser(interpolation=None)
    path = options.config.expanduser() if options.config else CONFIG
    if not options.no_config and (options.config or path.exists()):
        with path.open() as stream:
            config.read_file(stream)
    return config


def command(args, cwd, log=None, data=None):
    result = subprocess.run(list(map(str, args)), cwd=str(cwd), input=data,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = result.stdout.decode('utf8', 'replace')
    if log:
        with log.open('a') as stream:
            stream.write('$ ' + ' '.join(map(str, args)) + '\n' + text + '\n')
    if result.returncode:
        raise RuntimeError('Command failed: ' + str(args[0]) + '\n' + text[-2400:])
    return text.strip()


def inputs(suite, folder, mcnc):
    manifests = ROOT / 'suites'
    lines = (manifests / 'mcnc.sha256').read_text().splitlines()
    hashes = {name: digest for digest, name in (line.split(None, 1) for line in lines)}
    if suite == 'quick':
        directory = ROOT / 'cases'
        names = (manifests / 'quick.txt').read_text().splitlines()
    else:
        if not mcnc:
            raise ValueError('The full suite requires --mcnc DIR or a configured MCNC path')
        directory = Path(mcnc).expanduser().resolve()
        names = sorted(hashes)
    if len(set(names)) != len(names) or len(names) != (235 if suite == 'full' else 32):
        raise ValueError('Incomplete regression suite')
    for name in names:
        if not re.fullmatch(r'(SAT|UNSAT)/[^/]+\.aig', name) or name not in hashes:
            raise ValueError('Invalid case name: ' + name)
        target = folder / name
        target.parent.mkdir(exist_ok=True)
        target.write_bytes((directory / name).read_bytes())
        if sha(target) != hashes[name]:
            raise ValueError('Input checksum mismatch: ' + str(directory / name))
    return names


def test_root(src):
    """Source-only checkouts use the test suite next to this runner."""
    return src if (src / 'test' / 'CMakeLists.txt').is_file() else ROOT.parent


def record_sources(src, report):
    """Identify a working tree even when it has no Git history or has local changes."""
    files = [src / 'CMakeLists.txt', src / 'cirsat.cpp']
    if (src / 'Makefile').is_file():
        files.append(src / 'Makefile')
    for base in (src / 'include', src / 'src', src / 'lib', test_root(src) / 'test', ROOT):
        # The suite manifests already pin every circuit digest.
        files.extend(p for p in base.rglob('*') if p.is_file() and '__pycache__' not in p.parts
                     and not (base == ROOT and p.suffix == '.aig'))
    manifest = report / 'current.sha256'
    with manifest.open('w') as stream:
        for path in sorted(files):
            stream.write(f'{sha(path)}  ./{os.path.relpath(str(path), str(src))}\n')
    return sha(manifest)


def build(src, output, report, role):
    if not (src / 'cirsat.cpp').is_file() or not (src / 'CMakeLists.txt').is_file():
        raise ValueError('Expected CirSAT sources in ' + str(src))
    log = report / (role + '-build.log')
    tests = 'ON' if role == 'current' else 'OFF'
    configure = ['cmake', '-S', src, '-B', output, '-DCMAKE_BUILD_TYPE=Release',
                 '-DBUILD_TESTING=' + tests]
    if role == 'current' and test_root(src) != src:
        configure.append('-DCIRSAT_TEST_DIR=' + str(test_root(src) / 'test'))
    command(configure, src, log)
    command(['cmake', '--build', output, '-j', '3'], src, log)
    return output / 'cirsat'


def baseline(options, config, src, report, temp):
    if options.no_baseline:
        return None, None
    if options.base:
        if command(['git', 'rev-parse', '--show-toplevel'], src) != str(src):
            raise ValueError('--base requires a Git repository rooted at --source')
        ref = options.base + '^{commit}'
        commit = command(['git', 'rev-parse', '--verify', '--end-of-options', ref], src)
        tree = temp / 'git-baseline'
        tree.mkdir()
        archive = subprocess.check_output(['git', 'archive', '--format=tar', commit], cwd=str(src))
        command(['tar', '-xf', '-'], tree, data=archive)
        return build(tree, temp / 'baseline-build', report, 'baseline'), commit
    configured = config.get('paths', 'baseline', fallback='')
    if not options.baseline and binaries.native_bundle() and not (options.config and configured):
        binaries.verify([binaries.BASELINE])
        return executable(binaries.BASELINE), str(binaries.BASELINE)
    path = options.baseline or configured
    if not path:
        return None, None
    binary = executable(Path(path).expanduser().resolve())
    expected = config.get('paths', 'baseline_sha256', fallback='')
    if not options.baseline and expected and sha(binary) != expected:
        raise ValueError('Configured baseline checksum mismatch')
    return binary, str(binary)


def checks(src, binary, report):
    start = time.monotonic()
    log = report / 'checks.log'
    out = command(['ctest', '--output-on-failure', '--timeout', '60'], binary.parent, log)
    if not re.search(r'100% tests passed.*out of [1-9]\d*', out):
        raise RuntimeError('Expected a nonempty, passing CTest suite\n' + out[-1000:])
    print('CTest: PASS')
    print(command([sys.executable, '-B', '-S', ROOT.parent / 'test/validate.py', '--binary', binary], src, log))
    print('Correctness checks: %.2f s' % (time.monotonic() - start))


def execute(options, config, state, report, temp, meta):
    src = options.source.expanduser().resolve()
    mcnc = options.mcnc or config.get('paths', 'mcnc', fallback='')
    metadata, groups = None, None
    if options.suite in ('bench', 'compare'):
        metadata = circuits.prepare(options.suite, temp)
        names = list(metadata)
        groups = circuits.groups(options.suite, metadata)
        meta['manifests'] = {n: sha(circuits.SUITES / (n + '.tsv'))
                             for n in (['compare', 'bench'] if options.suite == 'bench' else ['compare'])}
    else:
        names = inputs(options.suite, temp, mcnc)
    meta['case_count'] = len(names)
    external = {}
    converter = None
    if options.compare:
        external = binaries.resolve(config, system=options.system_tools, explicit_config=bool(options.config))
        meta['tool_paths'] = {name: str(path) for name, path in external.items()}
        if external['MiniSat'] == binaries.BUNDLE / 'minisat':
            library = binaries.BUNDLE / binaries.MINISAT_LIB
            meta['tool_paths'][library.name] = str(library)
            meta['minisat_library_sha256'] = sha(library)
        for name, path in meta['tool_paths'].items():
            print(f'{name}: {path}')
        converter = external.pop('aigtocnf')
        meta['converter'] = sha(converter)

    base, revision = baseline(options, config, src, report, temp)
    print('Baseline:', revision or 'none (checking known answers)')
    if base == binaries.BASELINE:
        meta['baseline_label'] = binaries.BASELINE_LABEL
        print('Baseline version:', binaries.BASELINE_LABEL)
    print('Building working tree:', src)
    # Keep independent CMake caches for checkouts in different directories.
    key = hashlib.sha256(os.fsencode(str(src))).hexdigest()[:16]
    meta['source_manifest'] = record_sources(src, report)
    current = build(src, state / 'cache' / key, report, 'current')
    tools = {'current': current}
    if base:
        tools['baseline'] = base
    tools.update(external)
    meta.update(source=str(src), baseline=revision, executables={k: sha(v) for k, v in tools.items()})
    if (src / '.git').exists() and shutil.which('git'):
        head = subprocess.run(['git', 'rev-parse', '--verify', 'HEAD'], cwd=str(src),
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if not head.returncode:
            meta['working_tree_head'] = head.stdout.decode().strip()
    checks(src, current, report)
    print(f'{options.suite}: {len(names)} cases, {benchmark.LIMIT} s per solver, '
          f'{options.repeat} pass(es), {options.jobs} worker(s)')
    if base and meta['executables']['current'] == meta['executables']['baseline']:
        print('Current and baseline executables are identical. Timing differences reflect run noise.')
    records, stats = benchmark.run(tools, names, temp, report, options.repeat, converter, metadata, options.jobs)
    result = benchmark.summarize(tools, names, records, stats, options.suite, groups)
    if 'baseline_label' in meta:
        result['baseline_label'] = meta['baseline_label']
    csv_report.export(report, result, names, groups, metadata, records, stats)
    print('CSV: summary.csv, comparison.csv, statistics.csv')
    return result


def main():
    options = parse_args()
    config = settings(options)
    state = options.state.expanduser().resolve()
    results = state / 'results'
    results.mkdir(parents=True, exist_ok=True)
    (state / 'cache').mkdir(exist_ok=True)
    with (state / 'cache/run.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError('Another regression is using this cache')
        stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
        report = Path(tempfile.mkdtemp(prefix=stamp + '-' + options.suite + '-', dir=str(results)))
        print('Results:', report)
        start = time.monotonic()
        meta = dict(suite=options.suite, repeat=options.repeat, limit_s=benchmark.LIMIT,
                    compare=options.compare, jobs=options.jobs)
        try:
            with tempfile.TemporaryDirectory(prefix='cirsat-test-') as temp:
                result = execute(options, config, state, report, Path(temp), meta)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
            print('FAIL:', exc, file=sys.stderr)
            result = dict(status='FAIL', errors=[str(exc)])
        result.update(meta, elapsed_s=time.monotonic() - start)
        summary = report / 'summary.json'
        summary.write_text(json.dumps(result, sort_keys=True, indent=2) + '\n')
        latest = results / ('latest-' + options.suite)
        if not latest.exists() or latest.is_symlink():
            link = report / '.latest'
            link.symlink_to(report.name)
            link.replace(latest)
        print('\n%s (%.1f s)  %s' % (result['status'], result['elapsed_s'], summary))
        return int(result['status'] == 'FAIL')


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, configparser.Error, RuntimeError) as exc:
        sys.exit('FAIL: ' + str(exc))
