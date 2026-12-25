"""Regression checks for helper liveness and test discovery in a split checkout."""

import tempfile
import unittest
from pathlib import Path

import check_js_node_test_separation as separation
import js_runtime_helper_audit as audit
import js_callable_census as census


class RuntimeAudits(unittest.TestCase):
    def test_moved_dispatch_and_missing_sources(self):
        misplaced = 'Item moved() { switch (op) { case JS_BUILTIN_MATH_ABS: return v; } }'
        self.assertEqual(census.invocation_cases(misplaced), 1)
        self.assertEqual(census.invocation_cases('/* ' + misplaced + ' */'), 0)
        factory = 'MvpLmdNativeEntry bind(int id) { switch(id){case JS_BUILTIN_X: return entry<1>;} }'
        self.assertEqual(census.invocation_cases(factory), 0)
        self.assertEqual(census.invocation_cases(factory.replace('entry<1>', 'invoke()')), 1)
        indirect = ('Item invoke(Context*, Item self) { const auto* entry = '
                    '((MvpLmdNativeCallable*)self.function)->state; return entry->builtin_id == JS_BUILTIN_X; }')
        self.assertGreater(census.invocation_cases(indirect), 0)
        with self.assertRaises(FileNotFoundError):
            census.required_text({}, 'mir/js_mir_mir.cpp')

    def test_formatted_export_families_are_live(self):
        names = {f'js_call_export_{n}_into' for n in range(9)}
        emitter = (audit.ROOT / 'lambda/runtime/mir_function_value.hpp').read_text()
        candidates = names | {'js_call_export_name_into', 'js_registry_only'}
        self.assertEqual(audit.referenced_helpers(emitter, candidates) & candidates, names)
        self.assertFalse(audit.referenced_helpers('// "js_registry_only"', candidates))
        self.assertFalse(audit.consumer_file(Path('lambda/runtime/sys_func_registry.c')))
        self.assertFalse(audit.consumer_file(Path('lambda/runtime/no_js_stubs.cpp')))
        self.assertTrue(audit.consumer_file(Path('lambda/js/js_builtin_catalog.def')))

    def test_discover_untracked_tests_but_skip_dependencies(self):
        scratch = audit.ROOT / 'temp'
        scratch.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as tmp:
            suite = Path(tmp)
            for child in ('react/node_modules/pkg', 'react/local'):
                directory = suite / child
                directory.mkdir(parents=True)
                (directory / 'script.js').write_text('require("node:fs")')
            failures = separation.check_suite(suite, suite)
            self.assertEqual(len(failures), 1)
            self.assertIn('react/local/script.js', failures[0].replace('\\', '/'))


if __name__ == '__main__':
    unittest.main()
