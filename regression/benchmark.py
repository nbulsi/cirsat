"""Time the solvers, then check CirSAT models and counters in a separate pass."""

import hashlib
import json
import random
import re
import statistics
import subprocess
import time
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed

import binaries


LIMIT = 6
INTERNAL = ('current', 'baseline')
COUNTERS = ('decisions', 'conflicts', 'propagation_steps', 'restarts', 'learned_gates')


def invoke(args, limit=LIMIT):
    env = binaries.environment(args[0])
    start = time.perf_counter()
    try:
        proc = subprocess.run(list(map(str, args)), stdin=subprocess.DEVNULL, timeout=limit, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    except subprocess.TimeoutExpired:
        return None, time.perf_counter() - start, '', 'timeout'
    wall = time.perf_counter() - start
    return proc.returncode, wall, proc.stdout.decode('utf8', 'replace'), proc.stderr.decode('utf8', 'replace')


def verdict(name, code, output):
    if code is None:
        return 'TIMEOUT'
    if name in INTERNAL:
        lines = re.findall(r'^(SAT|UNSAT)$', output, re.MULTILINE)
        return lines[0] if code == 0 and len(lines) == 1 else 'ERROR'
    lines = re.findall(r'^(?:s )?(SAT|UNSAT)ISFIABLE\s*$', output, re.MULTILINE)
    if len(lines) == 1 and code == {'SAT': 10, 'UNSAT': 20}[lines[0]]:
        return lines[0]
    return 'ERROR'


def verify_aig(path, output):
    """Evaluate the returned assignment directly on a binary combinational AIG."""
    bits = re.findall(r'^Input (\d+): ([01])$', output, re.MULTILINE)
    with path.open('rb') as stream:
        header = stream.readline().split()
        if len(header) != 6 or header[0] != b'aig':
            raise ValueError('expected a binary AIGER input')
        n, inputs, latches, outputs, gates = map(int, header[1:])
        if latches or n != inputs + gates or not outputs:
            raise ValueError('expected a combinational AIG with at least one output')
        if [int(i) for i, _ in bits] != list(range(inputs)):
            raise ValueError('missing or malformed input assignment')
        targets = [int(stream.readline()) for _ in range(outputs)]
        values = [0] + [int(bit) for _, bit in bits]

        def delta():
            number = shift = 0
            while True:
                byte = stream.read(1)
                if not byte:
                    raise ValueError('truncated AIG input')
                number |= (byte[0] & 127) << shift
                if byte[0] < 128:
                    return number
                shift += 7

        def literal(x):
            return values[x >> 1] ^ (x & 1)

        for gate in range(inputs + 1, n + 1):
            left = 2 * gate - delta()
            right = left - delta()
            values.append(literal(left) & literal(right))
        if not all(literal(target) for target in targets):
            raise ValueError('model does not satisfy all AIG outputs')


def measure(name, binary, aig, cnf, conversion):
    if name in INTERNAL:
        args = ['solve', aig]
    elif name == 'MiniSat':
        args = ['-verb=0', cnf]
    else:
        args = ['-q', '-n', cnf]
    code, wall, out, err = invoke([binary] + args)
    result = verdict(name, code, out)
    row = dict(solver=name, verdict=result, exit_code=code, wall_s=wall,
               convert_s=0 if name in INTERNAL else conversion)
    if result == 'ERROR':
        row['output'] = (out + '\n' + err)[-600:]
    return row


def diagnostics(name, binary, aig, expected):
    code, _, out, err = invoke([binary, 'solve', aig, '--verbose', '--stats'], 2 * LIMIT)
    if verdict(name, code, out) != expected:
        raise ValueError('inconsistent diagnostic result ' + (err or out)[-300:])
    if expected == 'SAT':
        verify_aig(aig, out)
    counters = re.findall(r'^c ([\w ]+):\s*(\d+)$', out, re.MULTILINE)
    return {key.strip().replace(' ', '_'): int(value) for key, value in counters}


def run(tools, names, folder, report, repeat, converter, metadata=None, jobs=1):
    records = defaultdict(list)

    def path(case):
        return folder / (case + '.aig' if metadata else case)

    def timed(case, reverse):
        aig = path(case)
        info = metadata[case] if metadata else {'expected': aig.parent.name}
        cnf = aig.with_suffix('.cnf')
        conversion = 0
        if converter:
            code, conversion, _, err = invoke([converter, aig, cnf])
            if code != 0 or not cnf.is_file() or not cnf.stat().st_size:
                raise RuntimeError('Conversion failed for ' + case + ': ' + err[-500:])
            if metadata and hashlib.sha256(cnf.read_bytes()).hexdigest() != info['cnf_sha256']:
                raise ValueError('CNF checksum mismatch: ' + case)
        # A worker runs all solvers on one circuit in turn, sharing a single CNF.
        rows = []
        for name in (reversed(list(tools)) if reverse else tools):
            row = measure(name, tools[name], aig, cnf, conversion)
            row.update(case=case, expected=info['expected'])
            rows.append(row)
        if converter:
            cnf.unlink()
        return rows

    def check(case):
        entries = []
        for name in tools:
            if name not in INTERNAL:
                continue
            rows = records[name, case]
            answers = {r['verdict'] for r in rows} & {'SAT', 'UNSAT'}
            if len(answers) != 1:
                continue
            answer = answers.pop()
            if rows[0]['expected'] not in (answer, 'UNKNOWN'):
                continue
            entry = dict(case=case, solver=name, verdict=answer)
            try:
                entry['stats'] = diagnostics(name, tools[name], path(case), answer)
                entry['model_checked'] = answer == 'SAT'
            except ValueError as exc:
                entry['error'] = str(exc)
            entries.append(entry)
        return entries

    stats = {}
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        with (report / 'cases.jsonl').open('w') as log:
            for rep in range(repeat):
                order = list(names)
                random.Random(137 + rep).shuffle(order)
                tasks = [pool.submit(timed, case, (idx + rep) % 2) for idx, case in enumerate(order)]
                for count, task in enumerate(as_completed(tasks), 1):
                    for row in task.result():
                        row['round'] = rep + 1
                        records[row['solver'], row['case']].append(row)
                        log.write(json.dumps(row) + '\n')
                    log.flush()
                    if count % 50 == 0 or count == len(names):
                        print(f'Round {rep + 1}/{repeat}: {count}/{len(names)} circuits')
        print('Checking CirSAT models and collecting counters separately...')
        with (report / 'stats.jsonl').open('w') as log:
            for entries in pool.map(check, names):
                for entry in entries:
                    if 'stats' in entry:
                        stats[entry['solver'], entry['case']] = entry['stats']
                    log.write(json.dumps(entry) + '\n')
    return records, stats


def unknown_results(tools, names, records):
    """Keep historical UNKNOWN labels intact, even when a new answer is reported."""
    findings = {}
    for case in names:
        if records['current', case][0]['expected'] != 'UNKNOWN':
            continue
        answers = defaultdict(list)
        for solver in tools:
            for value in {r['verdict'] for r in records[solver, case]} & {'SAT', 'UNSAT'}:
                answers[value].append(solver)
        if answers:
            findings[case] = dict(answers)
    return findings


def case_score(name, case, records, stats):
    """Use the same verdict and timing rules in the console, JSON and CSV."""
    rows = records[name, case]
    expected = rows[0]['expected']
    answers = {row['verdict'] for row in rows} - {'TIMEOUT'}
    allowed = {'SAT', 'UNSAT'} if expected == 'UNKNOWN' else {expected}
    if (len(answers) > 1 or answers - allowed
            or (answers and name in INTERNAL and (name, case) not in stats)):
        return dict(verdict='ERROR', time_s=None, par2_s=None, unstable=False)
    times = [row['wall_s'] + row['convert_s'] for row in rows if row['verdict'] != 'TIMEOUT']
    missed = len(rows) - len(times)
    par2 = statistics.median(times + [2 * LIMIT] * missed)
    solved = len(times) > missed
    return dict(verdict=next(iter(answers)) if solved else 'TIMEOUT',
                time_s=statistics.median(times) if solved else None, par2_s=par2,
                unstable=bool(times and missed))


def score(name, cases, records, stats):
    """An answer without a reference label is reported separately."""
    solved = set()
    failures, timeouts, unstable, unconfirmed = [], [], [], []
    total = 0
    for case in cases:
        result = case_score(name, case, records, stats)
        if result['verdict'] == 'ERROR':
            failures.append(case)
            continue
        if result['unstable']:
            unstable.append(case)
        total += result['par2_s']
        if result['verdict'] == 'TIMEOUT':
            timeouts.append(case)
        else:
            solved.add(case)
            if records[name, case][0]['expected'] == 'UNKNOWN':
                unconfirmed.append(case)
    return solved, dict(solved=len(solved), correct=len(solved) - len(unconfirmed),
                        unconfirmed=unconfirmed, timeouts=timeouts, errors=failures,
                        par2_s=None if failures else total, unstable=unstable)


def totals(name, cases, records, stats):
    wall = sum(case_score(name, case, records, stats)['time_s'] for case in sorted(cases))
    values = {'time_s': wall}
    for key in COUNTERS:
        if all(key in stats[name, case] for case in cases):
            values[key] = sum(stats[name, case][key] for case in cases)
    return values


def group_scores(tools, groups, records, stats):
    """Count each case once per group. Group breakdowns deliberately overlap."""
    result = {}
    if groups:
        print('\nSolved by group     Cases ' + ''.join('%10s' % name for name in tools))
    for label, cases in groups.items():
        solved, scores = {}, {}
        for name in tools:
            solved[name], detail = score(name, cases, records, stats)
            scores[name] = dict(solved=detail['solved'], correct=detail['correct'],
                                timeouts=len(detail['timeouts']), errors=len(detail['errors']),
                                par2_s=detail['par2_s'])
        group = dict(count=len(cases), solvers=scores)
        if 'baseline' in tools:
            current, baseline = solved['current'], solved['baseline']
            common = current & baseline
            group.update(common=len(common), gains=sorted(current - baseline),
                         regressions=sorted(baseline - current))
            if common:
                group['joint'] = {name: totals(name, common, records, stats) for name in INTERNAL}
        result[label] = group
        if label in ('regular', 'challenge', 'performance', 'excluded', 'unknown') or label.startswith('suite/'):
            print('%-20s %4d ' % (label, len(cases)) + ''.join('%10d' % len(solved[n]) for n in tools))
        if label in ('regular', 'performance') and 'joint' in group:
            before, after = (group['joint'][n]['time_s'] for n in ('baseline', 'current'))
            print('  Joint time on %d circuits: %.3f -> %.3f s' % (group['common'], before, after))
        if label == 'performance':
            print('  PAR-2 (s)               ' + ''.join('%10.2f' % scores[n]['par2_s']
                  if scores[n]['par2_s'] is not None else '%10s' % 'invalid' for n in tools))
        if label == 'challenge':
            for case in cases:
                results = ['/'.join(r['verdict'] for r in records[n, case]) for n in tools]
                print('  %s  %s' % (case, '  '.join(results)))
    return result


def summarize(tools, names, records, stats, suite, groups=None):
    summary, solved, changes = {}, {}, {}
    errors, warnings = [], []
    print('\nSolver        Solved   Timeout   Wrong/error   PAR-2 (s)  No label')
    for name in tools:
        solved[name], result = score(name, names, records, stats)
        summary[name] = result
        score_s = 'invalid' if result['errors'] else '%.3f' % result['par2_s']
        print('%-12s %4d/%-4d %6d %12d %12s %9d' % (name, result['solved'], len(names),
              len(result['timeouts']), len(result['errors']), score_s, len(result['unconfirmed'])))
        if 0 < len(result['timeouts']) <= 10:
            print('  Timeouts: ' + ', '.join(result['timeouts']))
        if result['errors']:
            errors.append(name + ' wrong answer, invalid model or execution error: ' + ', '.join(result['errors']))
        if result['unstable']:
            warnings.append(name + ' intermittent timeouts: ' + ', '.join(result['unstable']))

    breakdown = group_scores(tools, groups or {}, records, stats)
    findings = unknown_results(tools, names, records)
    for case, answers in findings.items():
        if len(answers) > 1:
            errors.append('Disagreement on ' + case + ': ' + str(answers))
    if findings:
        print('New answers without historical labels: %d. See unknown_results in summary.json.' % len(findings))
    current = solved['current']
    if not current:
        errors.append('No solved current cases')
    if suite == 'quick' and summary['current']['timeouts']:
        errors.append('The quick suite requires every current case to finish')
    gains, lost = [], []
    common = current
    if 'baseline' in tools:
        common = current & solved['baseline']
        gains = sorted(current - solved['baseline'])
        lost = sorted(solved['baseline'] - current)
        if gains:
            print('Newly solved: ' + ', '.join(gains))
        if lost:
            warnings.append('No longer solved: ' + ', '.join(lost))
        if not common:
            errors.append('No jointly solved cases for comparison')
        else:
            print(f'\nBaseline -> current on {len(common)} jointly solved circuits')
            before = totals('baseline', common, records, stats)
            after = totals('current', common, records, stats)
            for key, base in before.items():
                if key not in after:
                    continue
                value = after[key]
                delta = (value / base - 1) * 100 if base else None
                changes[key] = dict(baseline=base, current=value, change_pct=delta)
                fmt = '%.3f' if key == 'time_s' else '%d'
                pct = '%+.2f%%' % delta if delta is not None else 'n/a'
                print('  %-19s %11s -> %11s   %s' % (key, fmt % base, fmt % value, pct))
            key_group = breakdown.get('regular') or breakdown.get('performance')
            if key_group and 'joint' in key_group:
                before, after = (key_group['joint'][n] for n in ('baseline', 'current'))
            if after['time_s'] > 1.05 * before['time_s'] + 0.001:
                warnings.append('Joint runtime increased by over 5%. Recheck with --repeat 3.')
    elif summary['current']['timeouts']:
        warnings.append('Current cases timed out without a comparison baseline')
    for message in errors:
        print('FAIL: ' + message)
    for message in warnings:
        print('WARN: ' + message)
    status = 'FAIL' if errors else ('WARN' if warnings else 'PASS')
    return dict(status=status, solvers=summary, changes=changes, common=len(common),
                groups=breakdown, unknown_results=findings,
                gains=gains, regressions=lost, errors=errors, warnings=warnings)
