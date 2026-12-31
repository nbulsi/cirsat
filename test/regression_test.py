"""Unit tests for the regression runner. No compiler or external solvers are needed."""

from collections import Counter
from contextlib import redirect_stdout
import configparser
import csv
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'regression'))
import benchmark
import binaries
import circuits
import regression
import report


class RegressionTests(unittest.TestCase):
    def test_baseline_selection(self):
        config = configparser.ConfigParser(interpolation=None)
        config.read_dict({'paths': {'baseline': sys.executable}})
        args = SimpleNamespace(base=None, baseline=None, no_baseline=False, config=None)
        with patch.object(binaries, 'native_bundle', return_value=True):
            def selected():
                return regression.baseline(args, config, ROOT, None, None)[0]

            self.assertEqual(selected(), binaries.BASELINE)
            args.config = Path('explicit.ini')
            self.assertEqual(selected(), Path(sys.executable).resolve())
            args.config = None
            args.baseline = Path(sys.executable)
            self.assertEqual(selected(), args.baseline.resolve())
            args.baseline = None
            args.no_baseline = True
            self.assertIsNone(selected())

    def test_bundled_comparison_tools(self):
        config = configparser.ConfigParser(interpolation=None)
        config.read_dict({'tools': {name: sys.executable for name in binaries.NAMES}})
        original = os.environ.get('LD_LIBRARY_PATH')
        with patch.object(binaries, 'native_bundle', return_value=True):
            bundled = binaries.resolve(config)
            for name, path in bundled.items():
                self.assertEqual(path, binaries.BUNDLE / name.lower())
            env = binaries.environment(bundled['MiniSat'])
            self.assertEqual(env['LD_LIBRARY_PATH'].split(os.pathsep)[0], str(binaries.BUNDLE))
            self.assertEqual(os.environ.get('LD_LIBRARY_PATH'), original)
            self.assertIsNone(binaries.environment(bundled['Kissat']))
            self.assertIsNone(binaries.environment(Path(sys.executable)))
            self.assertEqual(binaries.resolve(config, explicit_config=True)['Kissat'],
                             Path(sys.executable).resolve())
            self.assertEqual(binaries.resolve(config, system=True)['MiniSat'],
                             Path(sys.executable).resolve())
        with patch.object(binaries, 'native_bundle', return_value=False):
            self.assertEqual(binaries.resolve(config)['CaDiCaL'], Path(sys.executable).resolve())

    def test_changed_binary_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(binaries, 'BIN', Path(directory)):
            path = Path(directory) / 'tool'
            path.write_bytes(b'original')
            (path.parent / 'SHA256SUMS').write_text(binaries.sha(path) + '  tool\n')
            binaries.verify([path])
            path.write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
                binaries.verify([path])

    def test_bundled_suite(self):
        cases = (circuits.SUITES / 'quick.txt').read_text().splitlines()
        self.assertEqual(len(set(cases)), 32)
        self.assertEqual(sum(name.startswith('SAT/') for name in cases), 16)
        if (circuits.ROOT / 'cases').is_dir():
            with tempfile.TemporaryDirectory() as folder:
                self.assertEqual(regression.inputs('quick', Path(folder), None), cases)

    def test_bundled_benchmarks(self):
        for case, info in circuits.cases('compare').items():
            with self.subTest(case=case):
                path = circuits.DATA / (case + '.aig')
                self.assertTrue(path.is_file(), str(path))
                self.assertEqual(binaries.sha(path), info['aig_sha256'])

    def test_four_families(self):
        selected = circuits.cases('bench')
        groups = circuits.groups('bench', selected)
        cases = circuits.cases('compare')
        full = circuits.groups('compare', cases)
        self.assertEqual(len(cases), 402)
        self.assertEqual(len(full['performance']), 393)
        self.assertEqual(len(full['unknown']), 64)
        self.assertTrue(set(selected).issubset(full['performance']))
        self.assertEqual(Counter(i['suite'] for i in cases.values()),
                         {'EPFL': 20, 'ISCAS85': 11, 'MCNC': 219, 'LEC': 152})
        self.assertEqual(Counter(i['expected'] for i in selected.values()), {'SAT': 9, 'UNSAT': 27})
        self.assertEqual(len(groups['challenge']), 4)
        regular = [selected[k] for k in groups['regular']]
        self.assertEqual(Counter(i['difficulty'] for i in regular), {'easy': 10, 'medium': 14, 'hard': 8})
        self.assertEqual(Counter(i['size'] for i in regular), {'small': 8, 'medium': 18, 'large': 6})
        self.assertEqual(sum(i['category'] == 'arithmetic' for i in regular), 7)
        self.assertEqual(sum(i['category'] == 'random_control' for i in regular), 7)

    def test_unknown_and_disagreement(self):
        key = 'current', 'case'
        other = 'Kissat', 'case'
        records = {key: [dict(expected='UNKNOWN', verdict='TIMEOUT')]}
        _, result = benchmark.score('current', ['case'], records, {})
        self.assertEqual(result['timeouts'], ['case'])
        self.assertEqual(result['errors'], [])
        self.assertFalse(benchmark.unknown_results(['current'], ['case'], records))
        records[key] = [dict(expected='UNKNOWN', verdict='SAT', wall_s=1, convert_s=0)]
        stats = {key: {}}
        solved, result = benchmark.score('current', ['case'], records, stats)
        self.assertEqual(solved, {'case'})
        self.assertEqual(result['correct'], 0)
        self.assertEqual(result['unconfirmed'], ['case'])
        records[other] = [dict(expected='UNKNOWN', verdict='UNSAT', wall_s=1, convert_s=0.5)]
        with redirect_stdout(io.StringIO()):
            summary = benchmark.summarize(['current', 'Kissat'], ['case'], records, stats, 'compare')
        self.assertEqual(summary['status'], 'FAIL')
        self.assertIn('Disagreement', summary['errors'][0])
        self.assertEqual(summary['solvers']['Kissat']['par2_s'], 1.5)

    def test_challenge_timeouts_are_separate(self):
        groups = {'regular': ['a'], 'challenge': ['b']}
        tools = ['current', 'baseline']
        records, stats = {}, {}
        for solver in tools:
            records[solver, 'a'] = [dict(expected='SAT', verdict='SAT', wall_s=1, convert_s=0)]
            records[solver, 'b'] = [dict(expected='UNSAT', verdict='TIMEOUT')]
            stats[solver, 'a'] = {}
        with redirect_stdout(io.StringIO()):
            result = benchmark.summarize(tools, ['a', 'b'], records, stats, 'bench', groups)
        self.assertEqual(result['status'], 'PASS')
        self.assertEqual(result['groups']['regular']['common'], 1)
        self.assertEqual(result['groups']['challenge']['common'], 0)
        self.assertEqual(result['groups']['regular']['solvers']['current']['par2_s'], 1)

    def test_csv_views(self):
        names = ['a', 'b', 'c']
        tools = ['current', 'baseline', 'Kissat']
        records, stats = {}, {}
        groups = {'regular': names[:2], 'challenge': names[2:]}
        for solver in tools:
            for case in names:
                expected = 'SAT' if case == 'a' else 'UNSAT'
                verdict = 'TIMEOUT' if case == 'c' and solver == 'current' else expected
                records[solver, case] = [dict(expected=expected, verdict=verdict, wall_s=t,
                                              convert_s=0.1 if solver == 'Kissat' else 0)
                                         for t in (3, 1, 2)]
                if solver in benchmark.INTERNAL and verdict != 'TIMEOUT':
                    stats[solver, case] = dict(conflicts=3 if solver == 'current' else 4, decisions=0)
        with redirect_stdout(io.StringIO()):
            summary = benchmark.summarize(tools, names, records, stats, 'bench', groups)
        with tempfile.TemporaryDirectory() as folder:
            report.export(Path(folder), summary, names, groups, None, records, stats)

            def read(name):
                with (Path(folder) / name).open(newline='') as stream:
                    return list(csv.DictReader(stream))

            totals = read('summary.csv')
            self.assertEqual(len(totals), 9)
            self.assertEqual(float(totals[0]['par2_s']), 4 + 2 * benchmark.LIMIT)
            self.assertEqual(totals[0]['joint_cases'], '2')
            first, second, last = read('comparison.csv')
            self.assertEqual(first['current_check'], 'MODEL_OK')
            self.assertEqual(second['current_check'], 'CROSS_CHECKED')
            self.assertEqual(float(first['kissat_s']), 2.1)
            self.assertEqual(last['change'], 'LOST')
            self.assertEqual(last['current_s'], '')
            self.assertEqual(last['current_verdict'], 'TIMEOUT')
            counters = read('statistics.csv')
            self.assertEqual(float(counters[0]['conflicts_change_pct']), -25)
            self.assertEqual(counters[0]['decisions_change_pct'], '')
            self.assertEqual(counters[2]['current_conflicts'], '')
            self.assertEqual(counters[2]['conflicts_delta'], '')

    def test_models(self):
        circuit = ROOT / 'test/cases/and.aig'
        benchmark.verify_aig(circuit, 'Input 0: 1\nInput 1: 1\n')
        for invalid in ('Input 0: 1\n', 'Input 0: 0\nInput 1: 1\n', 'Input 0: 1\nInput 0: 1\n'):
            with self.assertRaises(ValueError):
                benchmark.verify_aig(circuit, invalid)
        constant = ROOT / 'test/cases/c17_constant.aig'
        with self.assertRaises(ValueError):
            benchmark.verify_aig(constant, ''.join(f'Input {i}: 0\n' for i in range(5)))

    def test_verdict_and_process_status_must_agree(self):
        self.assertEqual(benchmark.verdict('current', 0, 'UNSAT\n'), 'UNSAT')
        self.assertEqual(benchmark.verdict('current', 0, 'SAT\nUNSAT\n'), 'ERROR')
        self.assertEqual(benchmark.verdict('current', -11, 'SAT\n'), 'ERROR')
        self.assertEqual(benchmark.verdict('MiniSat', 10, 'SATISFIABLE\n'), 'SAT')
        self.assertEqual(benchmark.verdict('Kissat', 10, 's UNSATISFIABLE\n'), 'ERROR')
        self.assertEqual(benchmark.verdict('CaDiCaL', 20, 's UNSATISFIABLE\n'), 'UNSAT')

    def test_timeout_penalty_and_invalid_runs(self):
        key = ('current', 'circuit')
        records = {key: [dict(verdict='TIMEOUT', expected='SAT')]}
        solved, result = benchmark.score('current', ['circuit'], records, {})
        self.assertFalse(solved)
        self.assertEqual(result['par2_s'], 2 * benchmark.LIMIT)
        records[key].extend([dict(verdict='SAT', expected='SAT', wall_s=t, convert_s=0) for t in (1, 2)])
        _, result = benchmark.score('current', ['circuit'], records, {key: {}})
        self.assertEqual(result['par2_s'], 2)
        self.assertEqual(result['unstable'], ['circuit'])
        _, result = benchmark.score('current', ['circuit'], records, {})
        self.assertIsNone(result['par2_s'])
        records[key][0]['verdict'] = 'UNSAT'
        _, result = benchmark.score('current', ['circuit'], records, {key: {}})
        self.assertIsNone(result['par2_s'])


if __name__ == '__main__':
    unittest.main()
