"""Frozen, single-output CirSAT cases from the four benchmark families."""

import csv
from collections import Counter, defaultdict
import hashlib
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parent
DATA = ROOT / 'benchmarks'
SUITES = ROOT / 'suites'


def manifest(name):
    with (SUITES / (name + '.tsv')).open(encoding='utf-8', newline='') as stream:
        items = {}
        for row in csv.DictReader(stream, delimiter='\t'):
            case = row.pop('id')
            if not re.fullmatch(r'[A-Za-z0-9_]+/[A-Za-z0-9_.+-]+', case) or case in items:
                raise ValueError('Invalid or duplicate circuit ID: ' + case)
            items[case] = row
    return items


def cases(suite):
    all_cases = manifest('compare')
    for case, info in all_cases.items():
        if info['expected'] not in ('SAT', 'UNSAT', 'UNKNOWN') or info['performance'] not in ('0', '1'):
            raise ValueError('Invalid label or performance flag: ' + case)
        info['performance'] = info['performance'] == '1'
        info['final_ands'] = n = int(info['final_ands'])
        info['size'] = 'small' if n < 1000 else ('medium' if n < 10000 else 'large')
    clean = [i for i in all_cases.values() if i['performance']]
    if (len(all_cases) != 402 or len(clean) != 393 or len({i['body_sha256'] for i in clean}) != 393
            or any(i['constant'] != '0' for i in clean)):
        raise ValueError('Expected 402 files and 393 distinct nonconstant circuits')
    if suite == 'compare':
        return all_cases
    if suite != 'bench':
        raise ValueError('Unknown circuit suite: ' + suite)
    selected = {}
    for case, selection in manifest('bench').items():
        info = all_cases.get(case)
        if not info or not info['performance'] or info['expected'] == 'UNKNOWN':
            raise ValueError('Unsuitable benchmark case: ' + case)
        selected[case] = dict(info, **selection)
    if Counter(i['tier'] for i in selected.values()) != {'regular': 32, 'challenge': 4}:
        raise ValueError('Expected 32 regular and 4 challenge cases')
    return selected


def prepare(suite, folder):
    selected = cases(suite)
    for case, info in selected.items():
        path = case + '.aig'
        if not (DATA / path).is_file():
            raise ValueError('Missing bundled benchmark: %s. Check that the checkout is complete.' % (DATA / path))
        data = (DATA / path).read_bytes()
        if hashlib.sha256(data).hexdigest() != info['aig_sha256']:
            raise ValueError('AIG checksum mismatch: ' + case)
        target = folder / path
        target.parent.mkdir(exist_ok=True)
        target.write_bytes(data)
    return selected


def groups(suite, selected):
    groups = defaultdict(list)
    for case, info in selected.items():
        if suite == 'bench':
            groups[info['tier']].append(case)
            if info['tier'] == 'regular':
                groups['difficulty/' + info['difficulty']].append(case)
        elif info['performance']:
            groups['performance'].append(case)
        else:
            groups['excluded'].append(case)
        if info['performance']:
            for key in ('suite', 'size'):
                groups[key + '/' + info[key]].append(case)
            category = info['category']
            if category not in ('arithmetic', 'random_control'):
                category = 'other'
            groups['category/' + category].append(case)
        if info['expected'] == 'UNKNOWN':
            groups['unknown'].append(case)
    return dict(groups)
