#!/usr/bin/env python3
"""Find native function names without a live reference in the source scan."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from bisect import bisect_right
from collections import defaultdict
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[3]
CONFIG = Path(__file__).with_name("sgconfig.yml")
CPP = {".c", ".h", ".cc", ".cpp", ".cxx", ".hh", ".hpp", ".hxx", ".mm",
       ".inl", ".ipp", ".tcc"}
NATIVE = CPP | {".inc", ".def", ".s", ".S", ".asm", ".m"}
ENTRY_POINTS = {"main", "WinMain", "wmain", "wWinMain", "DllMain", "_main"}
GENERATED_OR_VENDOR = ("!**/tree-sitter*/**", "!**/lambda/mir/**",
                       "!**/lib/re2/**", "!**/lib/image/lib*/**",
                       "!**/lib/zip/**")
WORD = re.compile(rb"\b[A-Za-z_]\w*\b")
# Keep strings for generated imports and dlsym, including raw string literals.
# Match digit separators separately so apostrophes in numbers cannot hide code.
NON_CODE = re.compile(
    rb'(?:u8|u|U|L)?R"(?P<delimiter>[^\s()\\]{0,16})\(.*?\)(?P=delimiter)"'
    rb'|"(?:[^"\\\n]|\\.)*"'
    rb"|(?<=[0-9a-fA-F])'(?=[0-9a-fA-F])"
    rb"|'(?:[^'\\\n]|\\.)*'"
    rb"|//(?:[^\n\\]|\\[^\n]|\\\r?\n)*|/\*.*?\*/",
    re.S,
)
KEEP_SIGNATURE = re.compile(
    r"\b(?:virtual|override|final|maybe_unused|"
    r"EMSCRIPTEN_KEEPALIVE|\w+_API)\b"
    r"|\b__attribute__\s*\(\([^)]*\b"
    r"(?:constructor|destructor|used|retain|visibility|alias|ifunc)\b"
    r"|\b__declspec\s*\(\s*dllexport\b"
    r"|\[\[\s*gnu::(?:used|retain|constructor|destructor)\b"
)
RULE = """id: {kind}
language: cpp
severity: info
message: native function
rule:
  kind: {kind}
  has:
    kind: function_declarator
    stopBy:
      not:
        any:
          - kind: pointer_declarator
          - kind: reference_declarator
          - kind: attributed_declarator
    has:
      field: declarator
      any:
        - {{kind: identifier, pattern: $NAME}}
        - {{kind: field_identifier, pattern: $NAME}}
        - kind: qualified_identifier
          has:
            field: name
            any:
              - {{kind: identifier, pattern: $NAME}}
              - {{kind: field_identifier, pattern: $NAME}}
"""
RULES = "---\n".join(RULE.format(kind=kind) for kind in
                   ("function_definition", "declaration", "field_declaration"))


class Definition(NamedTuple):
    path: Path
    name_range: dict
    extent: dict
    is_static: bool


def native_files(paths):
    globs = [f"*{suffix}" for suffix in sorted(NATIVE)]
    args = [arg for glob in (*globs, *GENERATED_OR_VENDOR) for arg in ("-g", glob)]
    raw = subprocess.check_output(["rg", "--files", "-0", *args, "--", *paths])
    return {Path(os.fsdecode(path)).resolve() for path in raw.split(b"\0") if path}


def spelling(span):
    return span["byteOffset"]["start"]


def ast_rows(paths):
    command = ["ast-grep", "scan", "-c", str(CONFIG), "--inline-rules", RULES,
               "--json=stream"]
    # Bound argv on macOS and Linux, including alternate sibling checkout paths.
    batch = []
    size = 0
    for filename in (*sorted(paths), None):
        length = len(os.fsencode(filename)) + 1 if filename is not None else 0
        if batch and (filename is None or size + length > 48_000):
            with subprocess.Popen(command + batch, stdout=subprocess.PIPE) as scan:
                for line in scan.stdout:
                    yield json.loads(line)
                if scan.wait():
                    raise subprocess.CalledProcessError(scan.returncode, command)
            batch.clear()
            size = 0
        if filename is not None:
            batch.append(str(filename))
            size += length


def inventory(paths, reportable):
    definitions = defaultdict(list)
    declarations = defaultdict(lambda: defaultdict(set))
    protected = set()
    for row in ast_rows(p for p in paths if p.suffix in CPP):
        filename = Path(row["file"]).resolve()
        name_node = row["metaVariables"]["single"]["NAME"]
        name = name_node["text"]
        signature = row["text"].split("{", 1)[0]
        if KEEP_SIGNATURE.search(signature):
            protected.add(name)
        name_range = name_node["range"]
        declarations[filename][name].add(spelling(name_range))
        if row["ruleId"] == "function_definition" and filename in reportable:
            extent = row["range"]
            prefix = row["text"].encode()[:spelling(name_range) - spelling(extent)]
            definitions[name].append(Definition(filename, name_range, extent,
                                                bool(re.search(rb"\bstatic\b", prefix))))
    return definitions, declarations, protected


def reference_hits(path, candidates):
    data = path.read_bytes()
    if b"UNUSED_FUNCTION_OK" in data:
        for line in data.splitlines():
            # Scope suppressions to the name on the code side of the marker.
            code, delimiter, comment = line.partition(b"//")
            if delimiter and re.match(rb"\s*UNUSED_FUNCTION_OK\b", comment):
                yield from ((name, None) for name in WORD.findall(code) if name in candidates)
    # Ignore comments but preserve byte offsets for comparison with ast-grep.
    clean = NON_CODE.sub(lambda token: b" " * len(token[0])
                         if token[0].startswith(b"/") else token[0], data)
    for word in WORD.finditer(clean):
        if word[0] in candidates:
            yield word[0], word.start()


def build_roots(paths, candidates):
    live = set()
    mangled = set()
    for path in paths:
        for line in path.read_bytes().splitlines():
            if path.suffix in {".def", ".txt"}:
                line = line.split(b"#", 1)[0].split(b";", 1)[0]
            for word in WORD.findall(line):
                # Linker spellings can add a platform underscore or mangle C++ names.
                for name in (word, word.removeprefix(b"_")):
                    if name in candidates:
                        live.add(candidates[name])
                if word.startswith(b"_Z"):
                    mangled.add(word)
    if mangled:
        decoded = subprocess.check_output(["c++filt"], input=b"\n".join(sorted(mangled)) + b"\n")
        live.update(candidates[word] for word in WORD.findall(decoded) if word in candidates)
    return live


def default_paths():
    input_root = Path(os.environ.get("LAMBDA_INPUT_ROOT", ROOT / "lambda-input")).resolve()
    radiant_root = Path(os.environ.get("RADIANT_ROOT", ROOT / "radiant")).resolve()
    reportable = native_files([ROOT / "lambda", radiant_root / "radiant"])
    references = reportable | native_files([
        ROOT / "test", ROOT / "utils", input_root / "lib", input_root / "lambda",
        input_root / "test", radiant_root / "test",
    ])
    manifests = [ROOT / "lambda/jube/jube_host_exports.txt", ROOT / "lambda_host_exports.def",
                 ROOT / "lambda-input-full-cpp.def", ROOT / "build_lambda_config.json",
                 input_root / "build_targets.json", radiant_root / "build_targets.json"]
    return reportable, references, manifests


def display_path(path):
    return (path.relative_to(ROOT) if path.is_relative_to(ROOT) else path).as_posix()


def reachable(references, definitions, declarations, candidates, live):
    ranges = defaultdict(list)
    for name, sites in definitions.items():
        for path, _, extent, _ in sites:
            ranges[path].append((spelling(extent), extent["byteOffset"]["end"], name))

    names = set(candidates.values())
    private = {name for name in names
               if len(definitions[name]) == 1 and definitions[name][0].is_static}
    dependencies = defaultdict(set)
    for filename in sorted(references):
        bodies = sorted(ranges.get(filename, ()))
        starts = [start for start, _, _ in bodies]
        for token, offset in reference_hits(filename, candidates):
            name = candidates[token]
            if name in live or offset in declarations[filename].get(name, ()):
                continue
            index = bisect_right(starts, offset) - 1 if offset is not None else -1
            if index >= 0 and offset < bodies[index][1]:
                caller = bodies[index][2]
                # A self-call does not root a uniquely defined function. Follow
                # other edges only for same-file static helpers with known callers.
                if caller == name and len(definitions[name]) == 1:
                    continue
                if name in private and caller in names and definitions[name][0].path == filename:
                    dependencies[caller].add(name)
                    continue
            live.add(name)

    pending = list(live)
    while pending:
        newly_live = dependencies.get(pending.pop(), set()) - live
        live.update(newly_live)
        pending.extend(newly_live)
    return live


def report(paths):
    if paths:
        reportable = references = native_files(paths)
        manifests = [path for path in references if path.suffix == ".def"
                     and re.search(rb"^\s*EXPORTS\b", path.read_bytes(), re.M)]
    else:
        reportable, references, manifests = default_paths()
    definitions, declarations, protected = inventory(references, reportable)
    if not definitions:
        raise ValueError("ast-grep completed without discovering any function definitions")
    candidates = {name.encode(): name for name in definitions.keys() - protected - ENTRY_POINTS
                  if not name.isupper() and not name.startswith("__")}
    live = reachable(references, definitions, declarations, candidates,
                     build_roots(manifests, candidates))

    for name in sorted(set(candidates.values()) - live):
        for filename, span, _, _ in definitions[name]:
            print(json.dumps({
                "ruleId": "unused-function", "severity": "warning",
                "message": (f"Function `{name}` has no live native reference in this scan. "
                            "Check generated dispatch and external consumers before removing it."),
                "file": display_path(filename), "range": span, "text": name, "lines": "",
                "metadata": {"suppress": "UNUSED_FUNCTION_OK"}, "backend": "hybrid",
            }))


if __name__ == "__main__":
    try:
        report(sys.argv[1:])
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"unused-function: {error}")
