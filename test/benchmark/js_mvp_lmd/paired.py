#!/usr/bin/env python3
"""Compare the same checked microkernels across two LambdaJS release builds."""
import argparse
import json
import os
from pathlib import Path
import sys

from kernel_oracles import INTERPRETER, OBJECTS, RUN

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from run_benchmarks import check_release_build
from run_paired_benchmarks import compare_row, run_once
from benchmark_provenance import sha256_file


def kernel(binary, script, timeout, language, tier, expected, runtime, **options):
    env = {key: val for key, val in os.environ.items() if not key.startswith(('JS_', 'LAMBDA_'))}
    env.update(JS_EXEC_BACKEND=tier, JS_MIR_INTERP='0')
    command = [binary, 'js', '--no-log', '--timing', '-p', Path(script).read_text()]
    row = run_once(binary, script, timeout, language, tier, command=command, environment=env, **options)
    try:
        row['stdout_contains_expected'] = float(row.get('stable_stdout', '')) == expected
    except ValueError:
        row['stdout_contains_expected'] = False
    return row


def main():
    oracles = {**OBJECTS, **RUN, **INTERPRETER}
    parser = argparse.ArgumentParser(description=__doc__)
    for lane in ('control', 'candidate', 'output'):
        parser.add_argument('--' + lane, type=Path, required=True)
    parser.add_argument('--tier', choices=['ast', 'mir', 'auto'], action='append')
    parser.add_argument('--bench', choices=oracles, action='append')
    parser.add_argument('--pairs', type=int, default=7)
    parser.add_argument('--warmups', type=int, default=1)
    args = parser.parse_args()
    if args.pairs < 1 or args.warmups < 0:
        parser.error('need positive pairs and non-negative warmups')
    binaries = [path.resolve() for path in (args.control, args.candidate)]
    report = {'binaries': [], 'cases': []}
    for binary in binaries:
        check_release_build(exe_path=str(binary))
        report['binaries'].append({'path': str(binary), 'sha256': sha256_file(binary)})
    for name in args.bench or [n for n in oracles if n != 'numeric' and n not in INTERPRETER]:
        script = HERE / (name + '.js')
        for tier in args.tier or ['auto', 'mir', 'ast']:
            row = compare_row(*map(str, binaries), str(script), str(script), args.pairs, 120,
                              'js', tier, oracles[name], warmups=args.warmups, sample_runner=kernel)
            row.update(tier=tier, case=name, oracle=oracles[name], source_sha256=sha256_file(script))
            report['cases'].append(row)
            args.output.write_text(json.dumps(report, indent=2) + '\n')
            print(name, tier, row['control']['median_exec_ms'], row['candidate']['median_exec_ms'])
            if row['pairs_valid'] != args.pairs or not row['warmups_valid']:
                raise SystemExit(f'invalid timing or result for {name} {tier}')


if __name__ == '__main__':
    main()
