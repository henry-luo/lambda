#!/usr/bin/env python3
"""Verify that every JIT NO_GC import remains transitively allocation-free.

This is intentionally a conservative source-level call-graph check.  The JIT
registry is the classification authority: roots are read from its NO_GC rows,
then compared with the independently frozen audited list in the same file.
For project functions, direct calls are followed transitively.  Calls that
cannot be resolved to project code must be present in the small verified-leaf
set below; an unknown direct or member call fails the check.

The check does not attempt to classify all runtime functions.  Unknown imports
remain MAY_GC by construction, so only the deliberately exceptional NO_GC set
needs a proof that fails closed when its implementation changes.
"""

from __future__ import annotations

import re
import sys
from bisect import bisect_right
from dataclasses import dataclass
from pathlib import Path
from split_paths import logical_project_path, sibling_roots


ROOT = Path(__file__).resolve().parent.parent
REGISTRY = ROOT / "lambda" / "runtime" / "sys_func_registry.c"
INPUT_ROOT = sibling_roots()[0]
SOURCE_ROOTS = (ROOT / "lambda", INPUT_ROOT / "lib", INPUT_ROOT / "lambda" / "lambda.h",
                *(INPUT_ROOT / "lambda" / part
                  for part in ("core", "io", "network", "format", "input")))
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hh", ".hpp"}
HEADER_SUFFIXES = {".h", ".hh", ".hpp"}
SKIP_SOURCE_PARTS = {
    "node_modules", "package", "re2", "sqlite", "tree-sitter", "tree-sitter-bash",
    "tree-sitter-javascript", "tree-sitter-lambda", "tree-sitter-python",
    "tree-sitter-ruby", "tree-sitter-typescript",
}


# C/POSIX/compiler leaves whose implementations are outside the project.  Each
# is deterministic over caller-owned memory/scalars and cannot enter Lambda GC
# or generated code.  Adding an entry is a security-relevant review action.
VERIFIED_EXTERNAL_LEAVES = {
    # These compiler intrinsics only inspect the current native stack.
    "_AddressOfReturnAddress",
    "__builtin_frame_address",
    # Checked view offsets use compiler overflow operations on scalar values.
    "__builtin_add_overflow",
    "__builtin_mul_overflow",
    # The site census uses only statically lock-free widths (asserted in the
    # runtime), so these lower to instructions and cannot call Lambda GC.
    "__atomic_compare_exchange_n",
    "__atomic_fetch_add",
    "__atomic_load_n",
    "__atomic_store_n",
    "abort",
    "assert",
    # Process configuration and teardown registration are C-runtime calls.
    # They neither invoke a registered callback synchronously nor enter the
    # Lambda heap, so they are safe leaves for a NO_GC import path.
    "atexit",
    "d2it",
    # Sized-Item and pointer-tagging macros only pack caller-owned bits.
    "c2it",
    "i2it",
    "i8_to_item",
    "i16_to_item",
    "i32_to_item",
    "u8_to_item",
    "u16_to_item",
    "u32_to_item",
    "x2it",
    "y2it",
    "fmod",
    "floor",
    # Audited scalar math leaves used by the common pure-call metadata.
    "fabs",
    "ceil",
    "modf",
    "pow",
    "isinf",
    "signbit",
    "trunc",
    "getenv",
    "isnan",
    "isfinite",
    "k2it",
    "l2it",
    "__builtin_memcpy",
    # lib/str_simd.c (the str_find packed pair, GRP8): SSE2 and NEON
    # intrinsics and a bit scan are register operations over the caller's
    # bytes; they lower to instructions and cannot enter Lambda GC.
    "__builtin_ctzll",
    "_mm_and_si128",
    "_mm_cmpeq_epi8",
    "_mm_loadu_si128",
    "_mm_movemask_epi8",
    "_mm_or_si128",
    "_mm_set1_epi8",
    "vandq_u8",
    "vceqq_u8",
    "vdupq_n_u8",
    "vget_lane_u64",
    "vld1q_u8",
    "vorrq_u8",
    "vreinterpret_u64_u8",
    "vreinterpretq_u16_u8",
    "vshrn_n_u16",
    "lambda_float_ptr_to_item",
    "log_debug",
    # Diagnostic logging does not enter generated code or Lambda's collector.
    "log_error",
    "memcpy",
    "memchr",
    "memcmp",
    "memset",
    "strlen",
    "mpd_free",
    "mpd_isinfinite",
    "mpd_isinteger",
    # These scalar inspections/conversions mirror the existing qget_ssize
    # leaf: they inspect a caller-owned decimal and never enter Lambda.
    "mpd_isnegative",
    "mpd_isnan",
    "mpd_iszero",
    "mpd_qget_i64",
    "mpd_qget_ssize",
    "mpd_to_sci",
    "setjmp",
    "sigsetjmp",
    # Item tagging is a representation-only macro; it does not allocate or
    # enter the GC despite appearing as a call to the lexical scanner.
    "s2it",
    "strtod",
    "strcmp",
    "u2it",
}

# Inline Item/representation readers are methods rather than free functions,
# so their bodies are not reliably recoverable as unqualified call-graph
# nodes.  They only inspect the Item word or its already-owned payload.
VERIFIED_READER_METHODS = {
    "bool_value",
    "get_chars",
    # lambda.hpp: pointer masking and a tag check only; no payload allocation.
    "get_complex",
    "get_double",
    "get_decimal",
    "get_int56",
    "get_int64",
    "get_datetime",
    "get_datetime_ptr",
    "get_num_sized_as_double",
    "get_num_sized_as_int64",
    "get_num_type",
    "get_safe_binary",
    "get_safe_string",
    "get_safe_symbol",
    "get_uint64",
    "get_elem_type",
    "is_inline_int64",
    "type_id",
}

# These helpers encode scalars or write only the reserved number side stack.
# Their debug `AutoAssertNoGC` guard catches an unexpected collection; lexical
# expansion reaches OS page reservation and pre-reserved stack-fault recovery,
# neither of which enters Lambda GC (D6.2.2, D6.3.2). Keep the guard check
# below fail-closed if any audited boundary loses its assertion.
DYNAMICALLY_GUARDED_NO_GC = {
    "lambda_item_resolve_pending",
    "push_d",
    "box_int64_value",
    "box_uint64_value",
}

# Function-like language constructs and local RAII variable construction that
# the lexical call extractor can otherwise mistake for an indirect call.
NON_CALL_TOKENS = {
    "alignas", "alignof", "asm", "catch", "decltype", "defined", "do", "for", "if",
    "no_gc", "return", "sizeof", "static_assert", "switch", "while",
}

# Public allocation/collection and generated-code entry names.  Reaching one
# is always incompatible with NO_GC, even if a same-named definition was not
# found because it is supplied by another build configuration.
FORBIDDEN_PATTERNS = (
    re.compile(r"^heap_(?:alloc|calloc|alloc_class|alloc_obj|data_alloc|gc_collect|create_)") ,
    re.compile(r"^gc_(?:data_alloc|collect|collect_with_root_region)$"),
    re.compile(r"^js_(?:call_function|apply_function|apply_constructor|builtin_eval)$"),
    re.compile(r"^(?:malloc|calloc|realloc|aligned_alloc)$"),
)


@dataclass(frozen=True)
class FunctionBody:
    name: str
    path: Path
    line: int
    body: str
    file_local: bool = False


def strip_comments_and_literals(source: str, keep_literals: bool = False) -> str:
    """Blank comments/literal contents while preserving offsets and newlines."""
    out = list(source)
    i = 0
    n = len(source)
    while i < n:
        if source.startswith("//", i):
            end = source.find("\n", i + 2)
            if end < 0:
                end = n
            for j in range(i, end):
                out[j] = " "
            i = end
            continue
        if source.startswith("/*", i):
            end = source.find("*/", i + 2)
            end = n if end < 0 else end + 2
            for j in range(i, end):
                if out[j] != "\n":
                    out[j] = " "
            i = end
            continue
        if source[i] in {'"', "'"}:
            quote = source[i]
            j = i + 1
            while j < n:
                if source[j] == "\\":
                    j += 2
                    continue
                if source[j] == quote:
                    j += 1
                    break
                j += 1
            if not keep_literals:
                for k in range(i, min(j, n)):
                    if out[k] != "\n":
                        out[k] = " "
            i = j
            continue
        i += 1
    return "".join(out)


def matching_left(text: str, right: int, opening: str, closing: str) -> int:
    depth = 1
    i = right - 1
    while i >= 0:
        if text[i] == closing:
            depth += 1
        elif text[i] == opening:
            depth -= 1
            if depth == 0:
                return i
        i -= 1
    return -1


def matching_right(text: str, left: int, opening: str, closing: str) -> int:
    depth = 1
    i = left + 1
    while i < len(text):
        if text[i] == opening:
            depth += 1
        elif text[i] == closing:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def macro_arguments(text: str, open_paren: int) -> list[str]:
    """Split one macro invocation without treating nested expressions as args."""
    close_paren = matching_right(text, open_paren, "(", ")")
    if close_paren < 0:
        return []
    arguments: list[str] = []
    start = open_paren + 1
    paren_depth = bracket_depth = brace_depth = 0
    for index in range(start, close_paren):
        char = text[index]
        if char == "(":
            paren_depth += 1
        elif char == ")":
            paren_depth -= 1
        elif char == "[":
            bracket_depth += 1
        elif char == "]":
            bracket_depth -= 1
        elif char == "{":
            brace_depth += 1
        elif char == "}":
            brace_depth -= 1
        elif (char == "," and paren_depth == 0 and bracket_depth == 0 and
              brace_depth == 0):
            arguments.append(text[start:index])
            start = index + 1
    arguments.append(text[start:close_paren])
    return arguments


def forward_expression_bodies(
        clean: str, path: Path, newline_offsets: list[int]) -> list[FunctionBody]:
    """Expose JS_FORWARD_*_EXPRESSION wrappers to the lexical call graph.

    The wrappers expand to an ordinary return-only function. Treating the
    macro as opaque made audited NO_GC imports look undefined and hid the
    expression they actually execute.
    """
    result: list[FunctionBody] = []
    pattern = re.compile(r"\bJS_FORWARD(?:_STATIC)?_EXPRESSION\s*\(")
    for match in pattern.finditer(clean):
        open_paren = clean.find("(", match.start(), match.end())
        arguments = macro_arguments(clean, open_paren)
        if len(arguments) != 4:
            continue
        name_match = re.fullmatch(r"\s*([A-Za-z_]\w*)\s*", arguments[1])
        if not name_match:
            continue
        name = name_match.group(1)
        name_offset = clean.find(name, open_paren, matching_right(
            clean, open_paren, "(", ")"))
        if name_offset < 0:
            continue
        line = bisect_right(newline_offsets, name_offset) + 1
        result.append(FunctionBody(name, path, line, arguments[3],
                                   match.group(0).startswith("JS_FORWARD_STATIC_")))
    return result


def function_bodies(path: Path) -> list[FunctionBody]:
    source = path.read_text(encoding="utf-8", errors="replace")
    clean = strip_comments_and_literals(source)
    newline_offsets = [index for index, char in enumerate(source) if char == "\n"]
    result: list[FunctionBody] = []
    brace_pairs: dict[int, int] = {}
    brace_stack: list[int] = []
    paren_pairs: dict[int, int] = {}
    paren_stack: list[int] = []
    for index, char in enumerate(clean):
        if char == "{":
            brace_stack.append(index)
        elif char == "}" and brace_stack:
            brace_pairs[brace_stack.pop()] = index
        elif char == "(":
            paren_stack.append(index)
        elif char == ")" and paren_stack:
            paren_pairs[index] = paren_stack.pop()
    scope_declarations = re.compile(
        r"\b(?:(namespace)\s*(\w+(?:::\w+)*)?\s*|"
        r"(class|struct|union)\s+(\w+)\s*(?:final\s*)?(?::[^{};()]+)?)\{")
    scopes_at = {
        match.end() - 1: (match.group(2) or match.group(4) or "", match.group(1) is None)
        for match in scope_declarations.finditer(clean)
    }
    scopes: list[tuple[int, str, bool]] = []
    function_end = -1
    for brace, char in enumerate(clean):
        if char != "{":
            continue
        while scopes and scopes[-1][0] < brace:
            scopes.pop()
        if brace <= function_end:
            continue
        if brace in scopes_at and brace in brace_pairs:
            scope, is_class = scopes_at[brace]
            scopes.append((brace_pairs[brace], scope, is_class))
            continue
        close_paren = brace - 1
        while close_paren >= 0 and clean[close_paren].isspace():
            close_paren -= 1
        # Permit the ordinary post-parameter qualifiers used by project code.
        if close_paren < 0 or clean[close_paren] != ")":
            window_start = max(0, brace - 160)
            candidates = [m.end() - 1 for m in re.finditer(r"\)", clean[window_start:brace])]
            if not candidates:
                continue
            close_paren = window_start + candidates[-1]
            suffix = clean[close_paren + 1:brace]
            if re.search(r"[;={}\[\]]", suffix):
                continue
        open_paren = paren_pairs.get(close_paren, -1)
        if open_paren < 0:
            continue
        name_window_start = max(0, open_paren - 180)
        name_match = re.search(
            r"(?:[A-Za-z_]\w*::)*[~A-Za-z_]\w*$",
            clean[name_window_start:open_paren],
        )
        if not name_match:
            continue
        name_start = name_window_start + name_match.start()
        qualified_name = name_match.group(0)
        name = qualified_name.rsplit("::", 1)[-1]
        if name in NON_CALL_TOKENS or name.startswith("operator"):
            continue
        # A declaration/assignment between the previous statement boundary
        # and the candidate name means this is a call inside a control block,
        # not a function definition.
        boundary = max(clean.rfind(";", 0, name_start),
                       clean.rfind("}", 0, name_start),
                       clean.rfind("{", 0, name_start))
        prefix = clean[boundary + 1:name_start]
        # Do not mistake equality in a preprocessor macro for an assignment
        # preceding the function definition. The old broad `"=" in prefix`
        # check skipped inline helpers after comparison-heavy macros, leaving
        # their NO_GC bodies outside the transitive audit.
        if re.search(r"(?<![=!<>])=(?!=)", prefix) or re.search(
                r"\b(?:return|case|new)\b", prefix):
            continue
        body_end = brace_pairs.get(brace, -1)
        if body_end < 0:
            continue
        line = bisect_right(newline_offsets, name_start) + 1
        # Inline members inherit their lexical class; out-of-line members
        # already carry it on the declarator. Keep file-static definitions
        # private to their source, including anonymous namespace functions.
        scope = [part for _, part, _ in scopes if part]
        qualified_name = "::".join([*scope, qualified_name])
        member = any(is_class for _, _, is_class in scopes) or "::" in name_match.group(0)
        file_local = any(not part for _, part, _ in scopes) or (
            not member and bool(re.search(r"\bstatic\b", prefix)))
        result.append(FunctionBody(qualified_name, path, line,
                                   clean[brace + 1:body_end], file_local))
        function_end = body_end
    result.extend(forward_expression_bodies(clean, path, newline_offsets))
    return result


def recovery_checkpoint_name() -> str:
    """Return the import selected by the registry's platform conditional."""
    return "sigsetjmp" if sys.platform.startswith(("darwin", "linux")) else "setjmp"


def normalize_recovery_checkpoint_name(names: set[str]) -> set[str]:
    # The registry has one source row under a platform conditional. Raw source
    # extraction sees both branches in the text, while the compiled table has
    # exactly one; normalize the audit view to the current build platform.
    names.discard("setjmp")
    names.discard("sigsetjmp")
    names.add(recovery_checkpoint_name())
    return names


def extract_no_gc_names(registry: str) -> set[str]:
    # Expand metadata macro names from their definitions, so the transitive
    # audit follows the same NO_GC rows as the compiled import catalog.
    header = REGISTRY.with_suffix(".h").read_text(encoding="utf-8")
    metadata_macros = re.findall(
        r"#define\s+(JIT_IMPORT_\w+)\s+\{\s*JIT_EFFECT_NO_GC\b",
        header.replace("\\\n", ""),
    )
    initializer = r"\{\s*JIT_EFFECT_NO_GC"
    if metadata_macros:
        initializer += "|" + "|".join(re.escape(name) + r"\b" for name in metadata_macros)
    pattern = re.compile(
        r'\{"([^"]+)"\s*,\s*FPTR\([^)]*\)\s*,\s*(?:' + initializer + ")",
        re.MULTILINE,
    )
    clean = strip_comments_and_literals(registry, keep_literals=True)
    return normalize_recovery_checkpoint_name(set(pattern.findall(clean)))


def extract_frozen_audit_names(registry: str) -> set[str]:
    match = re.search(
        r'static const char\* audited\[\]\s*=\s*\{(?P<body>.*?)\};',
        registry,
        re.DOTALL,
    )
    if not match:
        raise ValueError("frozen audited NO_GC list not found")
    return normalize_recovery_checkpoint_name(
        set(re.findall(r'"([^"]+)"', match.group("body")))
    )


def extract_calls(body: str) -> tuple[set[str], set[str]]:
    direct: set[str] = set()
    members: set[str] = set()
    for match in re.finditer(r"(?<![\w:])((?:::)?(?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)\s*\(", body):
        name = match.group(1)
        leaf = name.rsplit("::", 1)[-1]
        if leaf in NON_CALL_TOKENS or leaf.isupper():
            continue
        prefix_end = match.start()
        while prefix_end and body[prefix_end - 1].isspace():
            prefix_end -= 1
        if body.endswith((".", "->"), 0, prefix_end):
            members.add(leaf)
        else:
            direct.add(name)
    return direct, members


def is_forbidden(name: str) -> bool:
    leaf = name.rsplit("::", 1)[-1]
    return any(pattern.search(leaf) for pattern in FORBIDDEN_PATTERNS)


def resolve_definitions(name: str, caller: FunctionBody | None,
                        definitions: dict[str, list[FunctionBody]]) -> list[FunctionBody]:
    scopes = [] if not caller or name.startswith("::") else caller.name.split("::")[:-1]
    name = name.removeprefix("::")
    for depth in range(len(scopes), -1, -1):
        qualified_name = "::".join([*scopes[:depth], name])
        candidates = definitions.get(qualified_name, [])
        if not caller:
            return candidates
        same_source = [body for body in candidates if body.file_local and body.path == caller.path]
        if same_source:
            return same_source
        visible = [
            body for body in candidates
            if not body.file_local or body.path.suffix in HEADER_SUFFIXES
        ]
        if visible:
            return visible
    return []


def relative(path: Path) -> str:
    return str(logical_project_path(path, ROOT))


def main() -> int:
    registry = REGISTRY.read_text(encoding="utf-8")
    no_gc_names = extract_no_gc_names(registry)
    try:
        frozen_names = extract_frozen_audit_names(registry)
    except ValueError as exc:
        print(f"gc-effects: {exc}", file=sys.stderr)
        return 1

    errors: list[str] = []
    if no_gc_names != frozen_names:
        missing = sorted(no_gc_names - frozen_names)
        stale = sorted(frozen_names - no_gc_names)
        if missing:
            errors.append("NO_GC imports missing from frozen audit: " + ", ".join(missing))
        if stale:
            errors.append("frozen audit entries no longer NO_GC: " + ", ".join(stale))

    definitions: dict[str, list[FunctionBody]] = {}
    for source_root in SOURCE_ROOTS:
        paths = (source_root,) if source_root.is_file() else source_root.rglob("*")
        for path in paths:
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            if any(part in SKIP_SOURCE_PARTS for part in path.parts):
                continue
            for function in function_bodies(path):
                definitions.setdefault(function.name, []).append(function)

    roots = sorted(no_gc_names - VERIFIED_EXTERNAL_LEAVES)
    visited: set[tuple[str, Path, int]] = set()
    stack: list[tuple[FunctionBody, tuple[str, ...]]] = []
    for name in reversed(roots):
        bodies = resolve_definitions(name, None, definitions)
        if not bodies:
            errors.append(f"unresolved audited function: {name}")
        stack.extend((body, (name,)) for body in bodies)
    while stack:
        function, path_to_name = stack.pop()
        identity = (function.name, function.path, function.line)
        if identity in visited:
            continue
        visited.add(identity)
        if function.name in DYNAMICALLY_GUARDED_NO_GC:
            if "AutoAssertNoGC" not in function.body:
                errors.append(
                    f"missing dynamic NO_GC guard: {' -> '.join(path_to_name)} "
                    f"at {relative(function.path)}:{function.line}"
                )
            continue
        direct, members = extract_calls(function.body)
        for member in sorted(members - VERIFIED_READER_METHODS):
            errors.append(
                f"unverified member call {' -> '.join(path_to_name)} -> {member} "
                f"at {relative(function.path)}:{function.line}"
            )
        for callee in sorted(direct):
            next_path = path_to_name + (callee,)
            if is_forbidden(callee):
                errors.append(
                    f"forbidden GC/re-entry path: {' -> '.join(next_path)} "
                    f"at {relative(function.path)}:{function.line}"
                )
                continue
            if callee.removeprefix("::") in VERIFIED_EXTERNAL_LEAVES:
                continue
            bodies = resolve_definitions(callee, function, definitions)
            if bodies:
                stack.extend((body, next_path) for body in bodies)
            else:
                errors.append(
                    f"unresolved call {' -> '.join(next_path)} "
                    f"at {relative(function.path)}:{function.line}"
                )

    if errors:
        print("gc-effects: NO_GC transitive audit failed", file=sys.stderr)
        for error in sorted(set(errors)):
            print(f"  - {error}", file=sys.stderr)
        return 1

    print(
        f"gc-effects: {len(no_gc_names)} NO_GC imports verified; "
        f"{len(visited)} project call-graph nodes"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
