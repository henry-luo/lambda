"""Replay the pinned Blender package goldens using a built headless Lambda."""
import argparse
import difflib
import json
import os
import subprocess
from pathlib import Path

from uv_export import read_uv_glb


ROOT = Path(__file__).resolve().parents[4]
MODES = ("auto", "interp", "jit", "jit-gc")


def execute(executable, path, mode):
    env = os.environ.copy()
    env["LAMBDA_HOME"] = str(ROOT / "lmd")
    env["LAMBDA_EXEC_BACKEND"] = "jit" if mode == "jit-gc" else mode
    for key in ("LAMBDA_GC_FORCE_EVERY", "LAMBDA_GC_POISON_FREED"):
        if mode == "jit-gc":
            env[key] = "1"
        else:
            env.pop(key, None)
    relpath = path.relative_to(ROOT)
    result = subprocess.run([str(executable), "--no-log", "run", str(relpath)], cwd=ROOT, env=env,
                            capture_output=True, text=True, encoding="utf-8", timeout=120)
    if result.returncode:
        raise RuntimeError(f"{mode} {relpath} exited {result.returncode}\n{result.stderr}{result.stdout}")
    return result.stdout


def qualify(executable):
    cases = sorted((ROOT / "test/lambda/proc").glob("blender_*.ls"))
    if not cases:
        raise ValueError("No Blender regression fixtures found")
    for mode in MODES:
        for case in cases:
            expected_path = case.with_suffix(".txt")
            expected = expected_path.read_text(encoding="utf-8")
            actual = execute(executable, case, mode)
            if expected != actual:
                diff = difflib.unified_diff(expected.splitlines(), actual.splitlines(),
                                            str(expected_path.relative_to(ROOT)), mode, lineterm="")
                raise ValueError(f"{mode} {case.name} differed from its golden\n" + "\n".join(diff))
        print(f"{mode}: {len(cases)} Blender goldens passed", flush=True)

    oracle = Path(__file__).resolve().parent
    candidate = ROOT / "temp/blender-uv-lambda.glb"
    candidate.parent.mkdir(exist_ok=True)
    prior_stamp = candidate.stat().st_mtime_ns if candidate.exists() else None
    execute(executable, oracle / "uv_export.ls", "auto")
    if not candidate.is_file() or candidate.stat().st_mtime_ns == prior_stamp:
        raise ValueError("Lambda did not write the candidate UV GLB")
    expected = json.loads((oracle / "reference-4.5.3.json").read_text(encoding="utf-8"))["uv_export"]
    if read_uv_glb(candidate) != expected:
        raise ValueError("Independent decoding found a difference from the Blender UV GLB fixture")
    print("GLB UV accessors and texture bindings matched Blender 4.5.3", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="Path to the built Lambda CLI")
    args = parser.parse_args()
    qualify(args.executable.resolve(strict=True))
