#!/usr/bin/env python3
"""Retire host artifacts whose generated source/include selection changed."""

import argparse
import hashlib
from pathlib import Path
import shutil


def check_identity(objects: Path, target: Path, identity: str) -> None:
    if objects.resolve() in (Path.cwd().resolve(), Path(objects.anchor or '/')) or target == Path('.'):
        raise ValueError('host build identity requires concrete object and target paths')
    stamp = objects / '.lambda-build-identity'
    targets = Path('.lambda-build-targets')
    target_key = hashlib.sha256(str(target.resolve()).encode()).hexdigest()
    target_stamp = targets / target_key
    objects_match = stamp.is_file() and stamp.read_text() == identity
    target_matches = target_stamp.is_file() and target_stamp.read_text() == identity
    if objects_match and target_matches:
        return
    # Make does not compare compiler include paths. Retire incompatible objects
    # and outputs, including on A -> B -> A and same-second switches.
    if not objects_match and objects.exists():
        shutil.rmtree(objects)
    target.unlink(missing_ok=True)
    objects.mkdir(parents=True, exist_ok=True)
    targets.mkdir(exist_ok=True)
    stamp.write_text(identity)
    # A fixed output can also switch profiles while its cached objects stay valid.
    target_stamp.write_text(identity)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--objects', type=Path, required=True)
    parser.add_argument('--target', type=Path, required=True)
    parser.add_argument('--identity', required=True)
    args = parser.parse_args()
    check_identity(args.objects, args.target, args.identity)
    print('ok')


if __name__ == '__main__':
    main()
