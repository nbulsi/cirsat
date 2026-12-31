"""Produce spreadsheet-friendly views of a completed benchmark run."""

import csv

import benchmark


def write_table(path, rows):
    with path.open('w', encoding='utf-8', newline='') as stream:
        writer = None
        for row in rows:
            if writer is None:
                writer = csv.DictWriter(stream, fieldnames=list(row))
                writer.writeheader()
            writer.writerow({k: round(v, 8) if isinstance(v, float) else v for k, v in row.items()})


def percent(current, baseline):
    if current is not None and baseline:
        return (current / baseline - 1) * 100
    return None


def summary_rows(summary, names, groups, scores):
    """One row per group and solver, with the overall totals first."""
    solvers = summary['solvers']
    for label, cases in [('all', names)] + list(groups.items()):
        results = solvers if label == 'all' else summary['groups'][label]['solvers']
        joint = []
        if 'baseline' in solvers:
            joint = [case for case in cases if all(scores[n, case]['time_s'] is not None
                                                   for n in benchmark.INTERNAL)]
        joint_times = {}
        if joint:
            for n in benchmark.INTERNAL:
                joint_times[n] = sum(scores[n, case]['time_s'] for case in joint)
        for solver, result in results.items():
            entries = [scores[solver, case] for case in cases]
            change = percent(joint_times.get('current'), joint_times.get('baseline'))
            yield dict(group=label, solver=solver, cases=len(cases), solved=result['solved'],
                       sat=sum(s['verdict'] == 'SAT' for s in entries),
                       unsat=sum(s['verdict'] == 'UNSAT' for s in entries),
                       known_matches=result['correct'], unconfirmed=result['solved'] - result['correct'],
                       timeouts=sum(s['verdict'] == 'TIMEOUT' for s in entries),
                       errors=sum(s['verdict'] == 'ERROR' for s in entries),
                       intermittent=sum(s['unstable'] for s in entries),
                       solved_time_s=sum(s['time_s'] or 0 for s in entries), par2_s=result['par2_s'],
                       joint_cases=len(joint) if solver in benchmark.INTERNAL and 'baseline' in solvers else None,
                       joint_time_s=joint_times.get(solver),
                       time_change_pct=change if solver == 'current' else None, run_status=summary['status'],
                       baseline_label=summary.get('baseline_label', ''))


def check_label(verdict, expected, independent):
    """Describe CirSAT evidence without claiming a proof for UNSAT."""
    if verdict == 'SAT':
        return 'MODEL_OK'
    if verdict == 'UNSAT':
        if independent:
            return 'CROSS_CHECKED'
        return 'LABEL_MATCH' if expected == verdict else 'UNCONFIRMED'
    return verdict


def comparisons(summary, names, metadata, records, scores):
    solvers = summary['solvers']
    for case in names:
        info = metadata[case] if metadata else {}
        expected = records['current', case][0]['expected']
        row = dict(case=case, suite=info.get('suite', 'MCNC'), category=info.get('category'),
                   task=info.get('task'), tier=info.get('tier'), difficulty=info.get('difficulty'),
                   size=info.get('size'), final_ands=info.get('final_ands'),
                   performance=info.get('performance'), expected=expected)
        external = {scores[n, case]['verdict'] for n in solvers if n not in benchmark.INTERNAL}
        disagreement = len(summary['unknown_results'].get(case, {})) > 1
        for solver in solvers:
            result = scores[solver, case]
            prefix = solver.lower() + '_'
            row[prefix + 'verdict'] = result['verdict']
            row[prefix + 's'] = result['time_s']
            row[prefix + 'par2_s'] = result['par2_s']
            if solver in benchmark.INTERNAL:
                row[prefix + 'check'] = check_label(result['verdict'], expected, 'UNSAT' in external)
        if 'baseline' in solvers:
            row['time_change_pct'] = percent(row['current_s'], row['baseline_s'])
        if disagreement:
            row['change'] = 'DISAGREEMENT'
        elif any(scores[n, case]['verdict'] == 'ERROR' for n in solvers):
            row['change'] = 'ERROR'
        elif case in summary['gains']:
            row['change'] = 'GAIN'
        elif case in summary['regressions']:
            row['change'] = 'LOST'
        else:
            row['change'] = ''
        row['intermittent'] = ','.join(n for n in solvers if scores[n, case]['unstable'])
        yield row


def statistics_rows(names, scores, stats):
    for case in names:
        row = dict(case=case, current_verdict=scores['current', case]['verdict'],
                   baseline_verdict=scores.get(('baseline', case), {}).get('verdict'))
        for key in benchmark.COUNTERS:
            for name in benchmark.INTERNAL:
                valid = scores.get((name, case), {}).get('time_s') is not None
                row[name + '_' + key] = stats.get((name, case), {}).get(key) if valid else None
            current, baseline = row['current_' + key], row['baseline_' + key]
            row[key + '_delta'] = current - baseline if None not in (current, baseline) else None
            row[key + '_change_pct'] = percent(current, baseline)
        yield row


def export(folder, summary, names, groups, metadata, records, stats):
    scores = {(solver, case): benchmark.case_score(solver, case, records, stats)
              for solver in summary['solvers'] for case in names}
    write_table(folder / 'summary.csv', summary_rows(summary, names, groups or {}, scores))
    write_table(folder / 'comparison.csv', comparisons(summary, names, metadata, records, scores))
    write_table(folder / 'statistics.csv', statistics_rows(names, scores, stats))
