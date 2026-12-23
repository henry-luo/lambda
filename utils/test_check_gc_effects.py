#!/usr/bin/env python3
"""Regressions for the source-level NO_GC call graph."""

from pathlib import Path
import tempfile
import unittest

from check_gc_effects import (
    ROOT, extract_calls, extract_no_gc_names, function_bodies, resolve_definitions,
)


class GcCallResolutionTest(unittest.TestCase):
    def test_call_resolution_preserves_scope_and_internal_linkage(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "temp") as directory:
            first = Path(directory) / "first.cpp"
            first.write_text("""
static int select() { return 1; }
namespace other {
class Writer {
public:
    static int select() { return 2; }
};
}
int public_entry() { return select() + other::Writer::select(); }
""")
            second = Path(directory) / "second.cpp"
            second.write_text("static int select() { return 3; }\n")
            definitions = {}
            for source in (first, second):
                for body in function_bodies(source):
                    definitions.setdefault(body.name, []).append(body)
            caller = definitions["public_entry"][0]
            direct, members = extract_calls(caller.body)
            self.assertEqual(direct, {"select", "other::Writer::select"})
            self.assertFalse(members)
            self.assertEqual([fn.path for fn in resolve_definitions("select", caller, definitions)],
                             [first])
            qualified = resolve_definitions("other::Writer::select", caller, definitions)
            self.assertEqual([fn.name for fn in qualified], ["other::Writer::select"])
            self.assertFalse(resolve_definitions("unrelated::select", caller, definitions))

    def test_effect_metadata_may_have_a_comment(self):
        names = extract_no_gc_names("""
{"example", FPTR(example),
 // only reads its argument
 {JIT_EFFECT_NO_GC, JIT_REENTRY_NO}},
""")
        self.assertIn("example", names)


if __name__ == "__main__":
    unittest.main()
