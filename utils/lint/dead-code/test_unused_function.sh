#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
CHECKER="$ROOT/utils/lint/dead-code/run_unused_function.sh"
FIXTURES="$ROOT/utils/lint/dead-code/fixtures"

ACTUAL=$("$CHECKER" "$FIXTURES" | jq -sr 'map(.text) | sort | .[]')
EXPECTED=$(cat <<'NAMES'
dead_dependency_fixture
dead_external_fixture
dead_pointer_fixture
dead_qualified_fixture
dead_recursive_fixture
dead_suppression_neighbor_fixture
NAMES
)
if [[ "$ACTUAL" != "$EXPECTED" ]]; then
  diff -u <(printf '%s\n' "$EXPECTED") <(printf '%s\n' "$ACTUAL") >&2
  exit 1
fi

if "$CHECKER" "$FIXTURES/function_catalog.def" >/dev/null 2>&1; then
  echo "unused-fn fixture: empty definition inventory must fail" >&2
  exit 1
fi
