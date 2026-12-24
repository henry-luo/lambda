#!/usr/bin/env node
'use strict';

// Lambda Test Suite Runner - Node.js rewrite
// Progress-based idle timeout: kills tests only when they stop producing output.
// Auto-scales parallelism to CPU count.

const { spawn } = require('child_process');
const { finished: streamFinished } = require('stream');
const fs = require('fs');
const path = require('path');
const os = require('os');
const { createWorkspace, snapshotExecutable } = require('./test_workspace.js');
const { gtestResultCounts } = require('./gtest_result_counts.js');

// ─── CLI argument parsing ──────────────────────────────────────────────────────

const args = process.argv.slice(2);
let targetSuite = '';
let excludeSuite = '';
let targetCategory = '';
let excludeTests = new Set();
let includeTests = new Set();
let rawOutput = false;
let parallelExecution = true;
let inputResultsFile = '';
let listTests = false;
let listBuildTargets = false;
let radiantBaseline = false;
let lambdaOwnedOnly = false;

function addSelectedTests(target, value) {
    if (!value) return;
    for (const name of value.split(',')) {
        const trimmed = name.trim();
        if (trimmed) {
            target.add(trimmed.replace(/\.exe$/, ''));
        }
    }
}

for (let i = 0; i < args.length; i++) {
    const arg = args[i];
    if (arg.startsWith('--target='))        targetSuite = arg.split('=')[1];
    else if (arg === '--target')            targetSuite = args[++i];
    else if (arg.startsWith('--exclude-target=')) excludeSuite = arg.split('=')[1];
    else if (arg === '--exclude-target')    excludeSuite = args[++i];
    else if (arg.startsWith('--exclude-test=')) addSelectedTests(excludeTests, arg.substring('--exclude-test='.length));
    else if (arg === '--exclude-test')       addSelectedTests(excludeTests, args[++i]);
    else if (arg.startsWith('--include-test=')) addSelectedTests(includeTests, arg.substring('--include-test='.length));
    else if (arg === '--include-test')       addSelectedTests(includeTests, args[++i]);
    else if (arg.startsWith('--category=')) targetCategory = arg.split('=')[1];
    else if (arg === '--category')          targetCategory = args[++i];
    else if (arg.startsWith('--input-results=')) inputResultsFile = arg.split('=').slice(1).join('=');
    else if (arg === '--input-results')     inputResultsFile = args[++i];
    else if (arg === '--raw')              rawOutput = true;
    else if (arg === '--sequential')       parallelExecution = false;
    else if (arg === '--parallel')         parallelExecution = true;
    else if (arg === '--radiant-baseline') radiantBaseline = true;
    else if (arg === '--lambda-owned')     lambdaOwnedOnly = true;
    else if (arg === '--list')             listTests = true;
    else if (arg === '--list-build-targets') listBuildTargets = true;
    else if (arg === '-h' || arg === '--help') {
        console.log(`Usage: node test/test_run.js [OPTIONS]
  --target=SUITES      Run only tests from the named suites, separated by commas
  --exclude-target=S   Exclude tests from specified suite (e.g. jube)
  --exclude-test=NAME  Exclude test executable base name (repeatable or comma-separated)
  --include-test=NAME  Select test executable base name (repeatable or comma-separated)
  --category=CAT       Run only tests from specified category (baseline, extended)
  --raw                Show raw test output without formatting
  --sequential         Run tests sequentially (default: parallel)
  --parallel           Run tests in parallel (default)
  --radiant-baseline   Use the reduced Radiant baseline selection
  --lambda-owned       Select tests whose sources are owned by Lambda
  --list               Print the selected test inventory as JSON without running it
  --list-build-targets  Print unique native build targets for the selection
  --help               Show this help message

Environment variables:
  LAMBDA_TEST_BIN_DIR       Override the directory containing test executables
  LAMBDA_TEST_OUTPUT_DIR    Override the directory containing result artifacts
  LAMBDA_TEST_IDLE_TIMEOUT   Override idle timeout in seconds (default: auto-scaled by CPU count/load)
  LAMBDA_TEST_HEAVY_LOAD     Set to 1 to bias idle timeout upward for full-suite parallel runs
  LAMBDA_TEST_MAX_CONCURRENT Cap nested GTest fan-out (default: CPU and suite reservation)
  LAMBDA_UI_TEST_JOBS        Override UI automation parallelism in suite runs
`);
        process.exit(0);
    } else {
        console.error(`Unknown option: ${arg}\nUse --help for usage information`);
        process.exit(1);
    }
}

// ─── Configuration ─────────────────────────────────────────────────────────────

const ROOT_DIR   = path.resolve(__dirname, '..');
const CONFIG_FILE = path.join(ROOT_DIR, 'build_lambda_config.json');
const TEST_OUTPUT_DIR = process.env.LAMBDA_TEST_OUTPUT_DIR
    ? path.resolve(ROOT_DIR, process.env.LAMBDA_TEST_OUTPUT_DIR)
    : path.join(ROOT_DIR, 'test_output');
const TEST_BINARY_DIR = process.env.LAMBDA_TEST_BIN_DIR
    ? path.resolve(ROOT_DIR, process.env.LAMBDA_TEST_BIN_DIR)
    : path.join(ROOT_DIR, 'test');
const IS_WINDOWS = process.platform === 'win32';

// Resolve ownership from the source, not a possibly stale executable in test/.
function testSourceOwner(source) {
    const relative = source.startsWith('test/') ? source : `test/${source}`;
    const owners = [
        ['lambda', ROOT_DIR],
        ['lambda-input', path.resolve(ROOT_DIR, process.env.LAMBDA_INPUT_ROOT || 'lambda-input')],
        ['radiant', path.resolve(ROOT_DIR, process.env.RADIANT_ROOT || 'radiant')],
    ];
    for (const [owner, root] of owners) {
        const candidate = path.resolve(root, relative);
        if (!fs.existsSync(candidate)) continue;
        const real = fs.realpathSync(candidate);
        for (const [actualOwner, actualRoot] of owners.slice(1)) {
            const resolvedRoot = fs.existsSync(actualRoot) ? fs.realpathSync(actualRoot) : actualRoot;
            if (real === resolvedRoot || real.startsWith(resolvedRoot + path.sep)) return actualOwner;
        }
        return owner;
    }
    return null;
}

const SCRIPT_TESTS = [
    {
        baseName: 'run_js_parity',
        script: 'test/run_js_parity.mjs',
        // test_js_gtest + Test262 baseline under pinned MIR and full AST; the
        // runners fan out their own workers and Test262 holds a run lock.
        suite: 'lambda',
        category: 'extended',
        displayName: 'JS Execution-Tier Parity',
        icon: '⚖️',
        runner: 'node',
        args: [],
        exclusive: true,
    },
];

// Idle timeout: if a test produces no output for this long, it's stuck.
// Scale by CPU count first, then add extra headroom for suite-wide parallel
// runs and already-busy machines so quiet but still-progressing tests do not
// get killed under contention.
function getIdleTimeoutConfig() {
    const envOverride = process.env.LAMBDA_TEST_IDLE_TIMEOUT;
    if (envOverride) {
        return {
            timeoutMs: parseInt(envOverride, 10) * 1000,
            source: `env override (${envOverride}s)`,
        };
    }

    const cpus = os.cpus().length;
    let baseMs = 240 * 1000;            // 4 min
    if (cpus >= 8) baseMs = 120 * 1000; // 2 min
    else if (cpus >= 4) baseMs = 180 * 1000; // 3 min

    const load1 = os.loadavg ? os.loadavg()[0] : 0;
    const loadRatio = cpus > 0 ? load1 / cpus : 0;
    const heavyLoadRequested = process.env.LAMBDA_TEST_HEAVY_LOAD === '1';

    let multiplier = 1.0;
    let reason = `cpu-scaled base (${cpus} CPUs)`;

    if (heavyLoadRequested) {
        multiplier = Math.max(multiplier, 1.5);
        reason = 'heavy-load suite mode';
    }
    if (loadRatio >= 1.5) {
        multiplier = Math.max(multiplier, 3.0);
        reason = `system load ${load1.toFixed(2)} on ${cpus} CPUs`;
    } else if (loadRatio >= 1.0) {
        multiplier = Math.max(multiplier, 2.0);
        reason = `system load ${load1.toFixed(2)} on ${cpus} CPUs`;
    } else if (loadRatio >= 0.75) {
        multiplier = Math.max(multiplier, 1.5);
        reason = `system load ${load1.toFixed(2)} on ${cpus} CPUs`;
    }

    const timeoutMs = Math.round(baseMs * multiplier);
    return {
        timeoutMs,
        source: multiplier > 1.0 ? `${reason}, x${multiplier.toFixed(1)}` : reason,
    };
}

const IDLE_TIMEOUT = getIdleTimeoutConfig();
const IDLE_TIMEOUT_MS = IDLE_TIMEOUT.timeoutMs;

// These targets execute hidden batch children and enforce this same ceiling
// internally in test_run.sh.
const LONG_RUNNING_TESTS = new Set([
    'test_lambda_gtest',
    'test_js_test262_gtest',
]);
const LONG_RUNNING_IDLE_TIMEOUT_MS = 600 * 1000;
// the DOM nodes suite includes WPT cases marked timeout=long that run millions of
// array-like property reads before producing any test output.
const WPT_DOM_NODES_IDLE_TIMEOUT_MS = 20 * 60 * 1000;

function getTestIdleTimeoutMs(baseName) {
    if (baseName === 'test_wpt_dom_nodes_gtest') {
        return Math.max(IDLE_TIMEOUT_MS, WPT_DOM_NODES_IDLE_TIMEOUT_MS);
    }
    if (LONG_RUNNING_TESTS.has(baseName)) {
        return Math.max(IDLE_TIMEOUT_MS, LONG_RUNNING_IDLE_TIMEOUT_MS);
    }
    return IDLE_TIMEOUT_MS;
}

// nested UI/layout/scene pools already reserve CPU workers; an inflated outer
// budget oversubscribes their compilation and layout work on the same cores.
function getMaxConcurrent(allowParallel = parallelExecution, sharedHost = true) {
    if (!allowParallel) return 1;
    const cpuScaled = Math.max(1, os.cpus().length - 1);
    const requested = parseInt(process.env.LAMBDA_TEST_MAX_CONCURRENT || '', 10);
    if (Number.isFinite(requested) && requested > 0) {
        return Math.min(cpuScaled, requested);
    }
    // Each GTest binary can launch its own compiler-worker pool. Keep the
    // baseline runner below the CPU count when its heavy-load mode is active;
    // otherwise the nested pools compete for memory and child processes can
    // die before emitting their result protocol.
    return sharedHost && process.env.LAMBDA_TEST_HEAVY_LOAD === '1'
        ? Math.min(cpuScaled, 4)
        : cpuScaled;
}

const MAX_CONCURRENT = getMaxConcurrent();
// sequential suites still allow bounded workers inside an opted-in test binary.
const MAX_CASE_CONCURRENT = getMaxConcurrent(true);
const MAX_EXCLUSIVE_CASE_CONCURRENT = getMaxConcurrent(true, false);

function caseBudget(testInfo) {
    if (!testInfo.exclusive) return MAX_CASE_CONCURRENT;
    // Exclusive suites run after the shared queue drains. Honor an explicit
    // request for more nested workers within the host and caller limits.
    return Math.min(MAX_EXCLUSIVE_CASE_CONCURRENT,
        Math.max(MAX_CASE_CONCURRENT, testInfo.caseWorkerSlots || 1));
}
const heartbeatSeconds = parseInt(process.env.LAMBDA_TEST_HEARTBEAT || '30', 10);
const HEARTBEAT_MS = (Number.isFinite(heartbeatSeconds) ? Math.max(10, heartbeatSeconds) : 30) * 1000;

// ─── Helpers ────────────────────────────────────────────────────────────────────

function loadConfig() {
    try {
        return JSON.parse(fs.readFileSync(CONFIG_FILE, 'utf8'));
    } catch (e) {
        console.error(`Error reading ${CONFIG_FILE}: ${e.message}`);
        process.exit(1);
    }
}

function ensureDir(dir) {
    fs.mkdirSync(dir, { recursive: true });
}

/** Get test suite category for a given executable base name */
function getTestSuiteCategory(config, baseName) {
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const src = t.source || '';
            // Match base name from source filename (strip path prefix and extension)
            const srcBase = path.basename(src).replace(/\.(c|cpp)$/, '');
            if (srcBase === baseName) return suite.suite;
        }
    }
    if (baseName === 'lambda_test_runner') return 'lambda-std';
    return 'unknown';
}

/** Get test display name */
function getTestDisplayName(config, baseName) {
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const srcBase = path.basename(t.source || '').replace(/\.(c|cpp)$/, '');
            if (srcBase === baseName) return t.name || baseName;
        }
    }
    return baseName;
}

/** Get test icon */
function getTestIcon(config, baseName) {
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const srcBase = path.basename(t.source || '').replace(/\.(c|cpp)$/, '');
            if (srcBase === baseName) return t.icon || '🧪';
        }
    }
    return '🧪';
}

/** Get suite display name */
function getSuiteDisplayName(config, suiteKey) {
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        if (suite.suite === suiteKey) return suite.name;
    }
    const fallback = {
        'library': '📚 Library Tests',
        'input': '📄 Input Processing Tests',
        'mir': '⚡ MIR JIT Tests',
        'lambda': '🐑 Lambda Runtime Tests',
        'lambda-std': '🧪 Lambda Standard Tests',
        'validator': '🔍 Validator Tests',
        'radiant': '🎨 Radiant Tests',
        'unknown': '🧪 Other Tests',
    };
    return fallback[suiteKey] || `🧪 ${suiteKey} Tests`;
}

/** Get test category from config */
function getTestCategory(config, baseName) {
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const binaryBase = (t.binary || '').replace(/\.exe$/, '');
            if (binaryBase === baseName) {
                return t.category || suite.category || 'baseline';
            }
        }
    }
    return 'baseline';
}

/** Check if a test executable is GTest-based (from config libraries) */
function isGtestTest(baseName, config) {
    if (baseName.endsWith('_gtest')) return true;
    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const srcBase = path.basename(t.source || '').replace(/\.(c|cpp)$/, '');
            if (srcBase === baseName) {
                const libs = t.libraries || [];
                return libs.includes('gtest') || libs.includes('gtest_main');
            }
        }
    }
    return false;
}

// ─── Test discovery ─────────────────────────────────────────────────────────────

function discoverTests(config) {
    const tests = [];

    for (const suite of config.test.test_suites) {
        if (suite.disabled) continue;
        for (const t of (suite.tests || [])) {
            if (t.disabled) continue;
            const src = t.source || '';
            let baseName = t.runner_name || path.basename(src).replace(/\.(c|cpp)$/, '');

            // Prefer GTest version for known Criterion tests
            const preferGtest = [
                'test_lambda', 'test_lambda_repl', 'test_lambda_proc',
                'test_mime_detect', 'test_css_files_safe', 'test_math',
                'test_math_ascii', 'test_markup_roundtrip', 'test_dir',
                'test_input_roundtrip',
            ];
            if (preferGtest.includes(baseName)) {
                const gtestExe = path.join(TEST_BINARY_DIR, `${baseName}_gtest.exe`);
                if (fs.existsSync(gtestExe)) {
                    baseName = baseName + '_gtest';
                }
            }

            // Skip Catch2 tests
            if (baseName.includes('catch2')) continue;

            // On Windows, only run gtest tests
            if (IS_WINDOWS && !baseName.includes('gtest')) continue;

            const executable = t.binary || `${baseName}.exe`;
            const exePath = path.join(TEST_BINARY_DIR, executable);
            const srcPath = path.join(ROOT_DIR, src.startsWith('test/') ? src : `test/${src}`);

            if (lambdaOwnedOnly || fs.existsSync(exePath) || fs.existsSync(srcPath)) {
                const libs = t.libraries || [];
                tests.push({
                    baseName,
                    source: src,
                    exePath,
                    suite: suite.suite,
                    category: t.category || suite.category || 'baseline',
                    displayName: t.name || baseName,
                    icon: t.icon || '🧪',
                    isGtest: baseName.endsWith('_gtest') || libs.includes('gtest') || libs.includes('gtest_main'),
                    runnerArgs: t.runner_args || [],
                    caseWorkers: t.case_workers || 1,
                    caseWorkersEnv: t.case_workers_env,
                    caseWorkerSlots: t.case_worker_slots || 1,
                    caseBatchSize: t.case_batch_size || 1,
                    caseBatchSizeEnv: t.case_batch_size_env,
                    caseWorkerArgs: t.case_worker_args || [],
                    isolatedCwd: t.isolated_cwd === true,
                    pinExecutables: t.pin_executables === true,
                    artifactDirs: t.artifact_dirs || [],
                    workerSlots: t.worker_slots || t.case_workers || 1,
                    workerSlotsEnv: t.worker_slots_env || t.case_workers_env,
                    workerArgs: t.worker_args || [],
                    buildTarget: path.basename(executable, '.exe'),
                    minimumPassed: t.minimum_passed || 0,
                    // Some GTest binaries launch their own worker processes; respect
                    // config-level serialization so nested async subprocesses are not
                    // starved by the outer suite scheduler.
                    exclusive: t.parallel === false || suite.parallel === false || t.exclusive === true,
                });
            }
        }
    }

    // Script checks share suite/category selection and reporting with native tests.
    const configuredScripts = (config.test.script_tests || [])
        .filter(t => !t.disabled)
        .map(t => ({
            ...t,
            baseName: t.runner_name || path.basename(t.script, path.extname(t.script)),
            displayName: t.name,
            runner: 'node',
            workerSlots: t.worker_slots || 1,
            workerSlotsEnv: t.worker_slots_env,
            exclusive: t.parallel === false,
        }));
    for (const scriptTest of [...SCRIPT_TESTS, ...configuredScripts]) {
        const scriptPath = path.join(ROOT_DIR, scriptTest.script);
        tests.push({
            ...scriptTest,
            scriptPath,
            exePath: scriptPath,
            isGtest: false,
        });
    }

    // Deduplicate by baseName
    const seen = new Set();
    return tests.filter(t => {
        if (seen.has(t.baseName)) return false;
        seen.add(t.baseName);
        return true;
    });
}

function withGtestExclusions(test, excluded) {
    const args = [...test.runnerArgs];
    const index = args.findIndex(arg => arg === '--gtest_filter' || arg.startsWith('--gtest_filter='));
    const separate = index >= 0 && args[index] === '--gtest_filter';
    const filter = index < 0 ? '*' : separate ? args[index + 1] : args[index].slice('--gtest_filter='.length);
    if (filter === undefined) throw new Error(`missing GTest filter: ${test.baseName}`);
    const restricted = `${filter}${filter.includes('-') ? ':' : '-'}${excluded.join(':')}`;
    if (index < 0) args.push(`--gtest_filter=${restricted}`);
    else if (separate) args[index + 1] = restricted;
    else args[index] = `--gtest_filter=${restricted}`;
    return { ...test, runnerArgs: args };
}

function filterTests(tests) {
    let result = tests;
    if (targetSuite) {
        const suites = new Set(targetSuite.split(','));
        result = result.filter(t => suites.has(t.suite));
    }
    if (excludeSuite)   result = result.filter(t => t.suite !== excludeSuite);
    if (excludeTests.size) result = result.filter(t => !excludeTests.has(t.baseName));
    if (includeTests.size) result = result.filter(t => includeTests.has(t.baseName));
    if (targetCategory) result = result.filter(t => t.category === targetCategory);
    if (lambdaOwnedOnly) {
        result = result.filter(t => {
            if (!t.source) return true; // Lambda-owned script runners have no native source.
            const owner = testSourceOwner(t.source);
            if (!owner) throw new Error(`test source not found in any project: ${t.source}`);
            return owner === 'lambda';
        });
    }
    if (targetCategory === 'baseline') {
        // keep LaTeX discoverable for focused runs and the full Lambda gate.
        result = result.map(t => t.suite === 'lambda' && t.baseName === 'test_lambda_gtest'
            ? withGtestExclusions(t, ['AutoDiscovered/LambdaScriptTest.ExecuteAndCompare/latex_*']) : t);
        // TeX security cases exercise the full document engine and run in the full Lambda gate.
        result = result.map(t => t.suite === 'lambda' && t.baseName === 'test_security_runtime_gtest'
            ? withGtestExclusions(t, ['*Tex*', '*InlineParsing*', '*CapturedMemberParsing*']) : t);
    }
    if (radiantBaseline) {
        // Keep the full inventory as the source of truth; the fast gate selects
        // named cases so new tests cannot silently change its coverage or cost.
        const cases = require('./radiant_baseline_cases.json');
        const fullOnlyCases = require('./radiant_full_only_cases.json');
        const fullOnly = new Set(['test_map_gtest', 'test_epub_reader_state']);
        result = result.filter(t => t.suite !== 'radiant' || !fullOnly.has(t.baseName));
        result = result.map(t => {
            const excluded = t.suite === 'radiant' && fullOnlyCases[t.baseName];
            if (excluded) {
                if (!excluded.length || new Set(excluded).size !== excluded.length || cases[t.baseName]) {
                    throw new Error(`invalid Radiant full-only case list: ${t.baseName}`);
                }
                // Preserve the full suite's existing positive and negative filters.
                return withGtestExclusions(t, excluded);
            }
            if (t.suite !== 'radiant' || !cases[t.baseName]) return t;
            const selected = cases[t.baseName];
            if (!selected.length || new Set(selected).size !== selected.length) {
                throw new Error(`invalid Radiant baseline case list: ${t.baseName}`);
            }
            return { ...t, runnerArgs: [...t.runnerArgs, `--gtest_filter=${selected.join(':')}`],
                expectedCases: selected.length };
        });
    }
    return result;
}

function parseDurationMs(value) {
    if (typeof value === 'number') return Math.max(0, value * 1000);
    if (typeof value !== 'string') return 0;

    const trimmed = value.trim();
    if (trimmed.endsWith('ms')) return Math.max(0, parseFloat(trimmed));
    if (trimmed.endsWith('s')) return Math.max(0, parseFloat(trimmed) * 1000);
    const numeric = parseFloat(trimmed);
    return Number.isFinite(numeric) ? Math.max(0, numeric * 1000) : 0;
}

let previousSuiteDurations;
function getPreviousDurationMs(baseName) {
    if (!previousSuiteDurations) {
        previousSuiteDurations = new Map();
        try {
            const summary = JSON.parse(fs.readFileSync(path.join(TEST_OUTPUT_DIR, 'test_summary.json'), 'utf8'));
            for (const test of (summary.level2_c_tests || [])) {
                previousSuiteDurations.set(test.test, test.duration_ms);
            }
        } catch (_) {}
    }
    // GTest assertion time omits subprocess pre-runs, especially the UI fixture pool.
    const elapsed = previousSuiteDurations.get(baseName);
    if (Number.isFinite(elapsed) && elapsed > 0) return elapsed;
    const jsonFile = path.join(TEST_OUTPUT_DIR, `${baseName}_results.json`);
    try {
        if (!fs.existsSync(jsonFile)) return 0;
        const data = JSON.parse(fs.readFileSync(jsonFile, 'utf8'));
        return parseDurationMs(data.time);
    } catch (_) {
        return 0;
    }
}

function formatDuration(ms) {
    if (ms > 0 && ms < 1000) {
        // keep positive sub-second runs visible instead of rounding them down to 0s.
        return `${Math.max(0.1, ms / 1000).toFixed(1)}s`;
    }
    const totalSeconds = Math.max(0, Math.round(ms / 1000));
    const minutes = Math.floor(totalSeconds / 60);
    const seconds = totalSeconds % 60;
    return minutes > 0 ? `${minutes}m${seconds.toString().padStart(2, '0')}s` : `${seconds}s`;
}

function getTestProperty(tc, key) {
    if (tc && Object.prototype.hasOwnProperty.call(tc, key)) return tc[key];
    if (!Array.isArray(tc.properties)) return null;
    const prop = tc.properties.find(p => p && p.key === key);
    return prop ? prop.value : null;
}

function getCapturedCaseDurationMs(tc) {
    const elapsedUs = Number(getTestProperty(tc, 'lambda_script_elapsed_us'));
    if (Number.isFinite(elapsedUs) && elapsedUs > 0) return elapsedUs / 1000;
    const elapsedMs = Number(getTestProperty(tc, 'lambda_script_elapsed_ms'));
    if (Number.isFinite(elapsedMs) && elapsedMs > 0) return elapsedMs;
    return 0;
}

function formatSecondsForGtest(ms) {
    return `${(ms / 1000).toFixed(3)}s`;
}

function normalizeGtestCaseTimes(jsonFile) {
    try {
        if (!fs.existsSync(jsonFile)) return;
        const data = JSON.parse(fs.readFileSync(jsonFile, 'utf8'));
        let changed = false;

        for (const suite of (data.testsuites || [])) {
            let suiteCaseMs = 0;
            let suiteHasCaptured = false;
            for (const tc of (suite.testsuite || [])) {
                const capturedMs = getCapturedCaseDurationMs(tc);
                if (capturedMs > 0) {
                    tc.time = formatSecondsForGtest(capturedMs);
                    suiteCaseMs += capturedMs;
                    suiteHasCaptured = true;
                    changed = true;
                } else {
                    suiteCaseMs += parseDurationMs(tc.time);
                }
            }
            if (suiteHasCaptured) {
                suite.time = formatSecondsForGtest(suiteCaseMs);
                suite.lambda_captured_case_time_ms = Math.round(suiteCaseMs);
            }
        }

        if (changed) {
            fs.writeFileSync(jsonFile, JSON.stringify(data, null, 2));
        }
    } catch (_) {
        // Keep the original gtest JSON if normalization cannot parse it.
    }
}

function testArtifactLabel(testInfo) {
    if (testInfo.runner === 'node') return testInfo.script;
    return path.basename(testInfo.exePath);
}

function appendArgValue(args, name, value) {
    if (args.some((arg, index) => arg === name || arg.startsWith(`${name}=`) || args[index - 1] === name)) {
        return args;
    }
    return [...args, name, value];
}

function scheduleTests(tests) {
    if (!parallelExecution) return tests;

    return tests
        .map((test, index) => ({
            test,
            index,
            previousDurationMs: getPreviousDurationMs(test.baseName),
        }))
        .sort((a, b) => {
            if (b.previousDurationMs !== a.previousDurationMs) {
                return b.previousDurationMs - a.previousDurationMs;
            }
            return a.index - b.index;
        })
        .map(entry => entry.test);
}

// ─── Run a single test with idle-timeout ────────────────────────────────────────

/**
 * Spawns a test executable and monitors its stdout/stderr.
 * Resets an idle timer on every line of output.
 * Kills the process if idle for its target-specific timeout.
 *
 * Returns: { passed, failed, total, status, failedTests[], timedOut }
 */
function runTest(testInfo) {
    const requestedWorkers = Number(process.env[testInfo.caseWorkersEnv] || testInfo.caseWorkers || 1);
    const budget = caseBudget(testInfo);
    const availableSlots = Math.min(budget, testInfo.allocatedSlots || budget);
    const caseWorkerSlots = Math.max(1, Math.min(availableSlots, testInfo.caseWorkerSlots || 1));
    const caseWorkers = Math.max(1, Math.min(budget,
        Math.floor(availableSlots / caseWorkerSlots), Math.floor(requestedWorkers) || 1));
    if (testInfo.isGtest && !testInfo.caseWorker && !testInfo.listCases &&
        !process.env.GTEST_TOTAL_SHARDS && (caseWorkers > 1 || testInfo.isolatedCwd || testInfo.caseWorkerSlots > 1)) {
        return runGtestCases(testInfo, caseWorkers, caseWorkerSlots);
    }
    return new Promise((resolve) => {
        const { baseName, exePath, scriptPath } = testInfo;
        const idleTimeoutMs = getTestIdleTimeoutMs(baseName);
        const testPath = testInfo.runner === 'node' ? scriptPath : exePath;
        const jsonFile = path.join(TEST_OUTPUT_DIR, `${baseName}_results.json`);
        const logFile = path.join(TEST_OUTPUT_DIR, `${baseName}.log`);
        ensureDir(path.dirname(logFile));
        try { fs.unlinkSync(jsonFile); } catch (_) {}

        if (!testPath || !fs.existsSync(testPath)) {
            fs.writeFileSync(logFile, `[${baseName}] ${testArtifactLabel(testInfo)} not found\n`);
            fs.writeFileSync(jsonFile, JSON.stringify({ summary: { passed: 0, failed: 1, total: 1 },
                results: [{ name: `${testArtifactLabel(testInfo)} not found`, pass: false }] }));
            resolve({
                passed: 0, failed: 1, total: 1,
                status: '❌ ERROR', failedTests: [`[${baseName}] ${testArtifactLabel(testInfo)} not found`],
                timedOut: false, logFile,
            });
            return;
        }

        const cwd = testInfo.cwd || (testInfo.isolatedCwd && !testInfo.listCases
            ? createWorkspace(ROOT_DIR, `${path.basename(exePath, '.exe')}-`) : undefined);
        const log = fs.createWriteStream(logFile);
        let logError = null;
        const finish = result => {
            // end callbacks alone can be skipped when a write stream fails.
            streamFinished(log, () => {
                if (logError) {
                    if (!result.failed) { result.failed = 1; result.total = (result.total || 0) + 1; }
                    result.status = '❌ ERROR';
                    result.failedTests = [...(result.failedTests || []),
                        `[${baseName}] log write failed: ${logError.message} (${logFile})`];
                }
                resolve(result);
            });
            log.end();
        };

        // Build argv based on test type
        let testArgs = [];
        let env = { ...process.env, ...testInfo.env };
        // parser/layout traces otherwise dominate baseline viewers and their nested workers.
        if (testInfo.suite === 'radiant' && testInfo.category === 'baseline') {
            env.LAMBDA_LOG_LEVEL = 'NOTICE';
        }
        if (testInfo.allocatedSlots) env.LAMBDA_TEST_MAX_CONCURRENT = String(testInfo.allocatedSlots);

        // Suppress ASan container-overflow false positives
        const existingAsan = env.ASAN_OPTIONS || '';
        env.ASAN_OPTIONS = existingAsan ? `${existingAsan}:detect_container_overflow=0` : 'detect_container_overflow=0';

        let command = cwd ? exePath : `./${path.relative(ROOT_DIR, exePath)}`;
        let spawnArgs = testArgs;

        if (testInfo.runner === 'node') {
            command = 'node';
            let scriptArgs = testInfo.args || [];
            if (targetCategory === 'baseline' && testInfo.baselineFixtureSource) {
                scriptArgs = appendArgValue(
                    scriptArgs,
                    '--fixture-source',
                    testInfo.baselineFixtureSource
                );
            }
            testArgs = appendArgValue(scriptArgs, '--report', jsonFile);
            spawnArgs = [scriptPath, ...testArgs];
        } else if (baseName === 'lambda_test_runner') {
            const tapFile = path.join(TEST_OUTPUT_DIR, `${baseName}_results.tap`);
            try { fs.unlinkSync(tapFile); } catch (_) {}
            testArgs = ['--test-dir', 'test/std', '--format', 'both',
                        '--json-output', jsonFile, '--tap-output', tapFile];
            if (rawOutput) testArgs.push('--verbose');
            spawnArgs = testArgs;
        } else if (testInfo.isGtest) {
            const jsonPath = IS_WINDOWS ? jsonFile.replace(/\//g, '\\') : jsonFile;
            testArgs = [`--gtest_output=json:${jsonPath}`, ...(testInfo.runnerArgs || [])];
            if (testInfo.listCases) testArgs.push('--gtest_list_tests');
            if (['test_js_gtest', 'test_wpt_html_parser_gtest', 'test_markdown_gtest'].includes(baseName) &&
                targetCategory === 'baseline') {
                testArgs.push('--baseline');
            }
            // Special filter for input roundtrip
            if (baseName === 'test_input_roundtrip_gtest') {
                testArgs.unshift('--gtest_filter=JsonTests.*');
            }
            if (path.basename(exePath) === 'test_ui_automation_gtest.exe') {
                const uiJobs = process.env.LAMBDA_UI_TEST_JOBS || '';
                if (uiJobs) {
                    testArgs.push('--jobs', uiJobs);
                }
            }
            if (testInfo.workerArgs?.length && testInfo.allocatedSlots) {
                testArgs.push(...testInfo.workerArgs, String(testInfo.allocatedSlots));
            }
            spawnArgs = testArgs;
        } else if (baseName === 'test_flex_standalone') {
            // No special args — output parsed manually
            spawnArgs = testArgs;
        } else {
            // Criterion-based: --json=FILE
            testArgs = [`--json=${jsonFile}`];
            spawnArgs = testArgs;
        }

        const child = spawn(command, spawnArgs, {
            cwd: cwd || ROOT_DIR,
            env,
            stdio: ['ignore', 'pipe', 'pipe'],
            detached: !IS_WINDOWS,
        });

        let outputLines = [];
        let listing = '';
        let idleTimer = null;
        let timedOut = false;
        let finished = false;

        function killChild() {
            // script adapters own child runners; reap their process group too.
            if (IS_WINDOWS) child.kill('SIGKILL');
            else {
                try { process.kill(-child.pid, 'SIGKILL'); } catch (_) { child.kill('SIGKILL'); }
            }
        }

        log.on('error', (err) => {
            // a full disk must fail this test and reap it, rather than crash Node.
            logError = err;
            if (idleTimer) clearTimeout(idleTimer);
            if (!finished) killChild();
            child.stdout.resume();
            child.stderr.resume();
        });
        log.on('drain', () => {
            child.stdout.resume();
            child.stderr.resume();
        });

        function writeLog(data) {
            if (logError) return;
            // both pipes share one sink; pause both until buffered writes drain.
            if (!log.write(data)) {
                child.stdout.pause();
                child.stderr.pause();
            }
        }

        function resetIdleTimer() {
            if (idleTimer) clearTimeout(idleTimer);
            if (finished || logError) return;
            idleTimer = setTimeout(() => {
                if (finished) return;
                timedOut = true;
                console.error(`   ⏰ ${baseName} idle for ${idleTimeoutMs / 1000}s — killing (stuck?)`);
                killChild();
                // A crashed descendant can retain a pipe after the test group is killed.
                child.stdout.destroy();
                child.stderr.destroy();
                child.unref();
                complete(null, null);
            }, idleTimeoutMs);
        }

        // Start the idle timer immediately
        resetIdleTimer();

        child.stdout.on('data', (data) => {
            resetIdleTimer();
            writeLog(data);
            if (testInfo.listCases) listing += data.toString();
            if (baseName === 'test_flex_standalone') outputLines.push(data.toString());
            if (rawOutput) process.stdout.write(data);
        });

        child.stderr.on('data', (data) => {
            resetIdleTimer();
            writeLog(data);
            if (rawOutput) process.stderr.write(data);
        });

        child.on('error', (err) => {
            if (finished) return;
            finished = true;
            if (idleTimer) clearTimeout(idleTimer);

            finish({
                passed: 0, failed: 1, total: 1,
                status: '❌ ERROR', failedTests: [`[${baseName}] spawn error: ${err.message}`],
                timedOut: false, logFile,
            });
        });

        child.on('close', complete);

        function complete(code, signal) {
            if (finished) return;
            finished = true;
            if (idleTimer) clearTimeout(idleTimer);

            if (testInfo.listCases) {
                finish({ listing, failed: timedOut || code !== 0 || signal ? 1 : 0,
                    timedOut, logFile, exitCode: code, signal });
                return;
            }

            if (timedOut) {
                // Write a timeout marker JSON so results aggregation works
                const timeoutJson = {
                    tests: 1, failures: 1, passed: 0,
                    testsuites: [{ name: 'timeout', tests: 1, failures: 1 }],
                };
                try { fs.writeFileSync(jsonFile, JSON.stringify(timeoutJson)); } catch (_) {}
            }

            // For standalone flex test, parse output manually
            if (baseName === 'test_flex_standalone') {
                const allOutput = outputLines.join('');
                const passCount = (allOutput.match(/PASS:/g) || []).length;
                const failCount = (allOutput.match(/FAIL:/g) || []).length;
                const total = passCount + failCount;
                const simpleJson = { tests: total, failures: failCount, passed: passCount };
                try { fs.writeFileSync(jsonFile, JSON.stringify(simpleJson)); } catch (_) {}
            }

            // Parse result JSON
            if (testInfo.isGtest) {
                normalizeGtestCaseTimes(jsonFile);
            }
            const result = parseTestResults(baseName, jsonFile, timedOut, idleTimeoutMs);
            result.logFile = logFile;
            result.exitCode = code;
            result.signal = signal;
            // A passing JSON file cannot override a crash or a failing child exit.
            const errors = [];
            if (!timedOut && (code !== 0 || signal)) {
                errors.push(signal ? `terminated by ${signal}` : `exited with code ${code}`);
            }
            if (!timedOut && result.total === 0) errors.push('runner returned no tests');
            if (!timedOut && testInfo.expectedCases && result.total !== testInfo.expectedCases) {
                errors.push(`expected ${testInfo.expectedCases} selected cases, got ${result.total}`);
            }
            if (!timedOut && result.passed < testInfo.minimumPassed) {
                errors.push(`expected at least ${testInfo.minimumPassed} passing tests, got ${result.passed}`);
            }
            if (errors.length) {
                if (result.failed === 0) { result.failed = 1; result.total++; }
                result.status = '❌ FAIL';
                result.failedTests.push(...errors.map(error => `[${baseName}] ${error} (see ${logFile})`));
            }
            finish(result);
        }
    });
}

// suites may opt into bounded batches to reuse expensive native modules between cases.
async function runGtestCases(testInfo, workers, caseWorkerSlots) {
    const { baseName } = testInfo;
    const jsonFile = path.join(TEST_OUTPUT_DIR, `${baseName}_results.json`);
    const logFile = path.join(TEST_OUTPUT_DIR, `${baseName}.log`);
    const start = Date.now();
    const previousTimes = new Map();
    try {
        const previous = JSON.parse(fs.readFileSync(jsonFile, 'utf8'));
        for (const suite of (previous.testsuites || [])) for (const tc of (suite.testsuite || [])) {
            previousTimes.set(`${suite.name}.${tc.name}`, getCapturedCaseDurationMs(tc) || parseDurationMs(tc.time));
        }
    } catch (_) {}
    try { fs.unlinkSync(jsonFile); } catch (_) {}
    const discovery = await runTest({ ...testInfo, baseName: `${baseName}_cases/list`, listCases: true });
    const errors = [];
    try { fs.copyFileSync(discovery.logFile, logFile); }
    catch (error) { errors.push(`GTest discovery log unavailable: ${error.message}`); }
    const names = [];
    let suite = '';
    const runDisabled = (testInfo.runnerArgs || []).includes('--gtest_also_run_disabled_tests') ||
        process.env.GTEST_ALSO_RUN_DISABLED_TESTS === '1';
    for (const line of (discovery.listing || '').split('\n')) {
        const content = line.split('#')[0].trimEnd();
        if (/^\S+\.$/.test(content)) suite = content.slice(0, -1);
        else if (suite && /^\s+\S+$/.test(content)) {
            const name = `${suite}.${content.trim()}`;
            if (runDisabled || !/(^|[/.])DISABLED_/.test(name)) names.push(name);
        }
    }
    if (discovery.failed) errors.push('GTest case discovery failed', ...(discovery.failedTests || []));
    if (!names.length) errors.push('GTest case discovery returned no tests');
    if (new Set(names).size !== names.length) errors.push('GTest case discovery returned duplicate tests');
    if (errors.length) {
        fs.writeFileSync(jsonFile, JSON.stringify({ summary: { passed: 0, failed: 1, total: 1 },
            results: [{ name: errors.join('; '), pass: false }] }));
        return { ...parseTestResults(baseName, jsonFile, false), logFile };
    }
    const runnerArgs = [];
    const originalArgs = testInfo.runnerArgs || [];
    for (let i = 0; i < originalArgs.length; i++) {
        if (originalArgs[i] === '--gtest_filter') { i++; continue; }
        if (!originalArgs[i].startsWith('--gtest_filter=')) runnerArgs.push(originalArgs[i]);
    }
    const cases = new Array(names.length);
    // seed split variants from a retired bundled case so the first run still balances expensive launches.
    const currentNames = new Set(names);
    for (const [previousName, elapsed] of [...previousTimes]) {
        if (currentNames.has(previousName)) continue;
        const variants = names.filter(name => name.startsWith(`${previousName}_`));
        for (const name of variants) if (!previousTimes.has(name)) previousTimes.set(name, elapsed / variants.length);
    }
    // start expensive cases first, keeping merged reports in discovery order.
    const queue = names.map((name, index) => ({ name, index })).sort((a, b) =>
        (previousTimes.get(b.name) || 0) - (previousTimes.get(a.name) || 0));
    const batchSize = Math.max(1, Math.floor(Number(process.env[testInfo.caseBatchSizeEnv] || testInfo.caseBatchSize)) || 1);
    const batches = Array.from({ length: Math.max(Math.min(workers, names.length), Math.ceil(names.length / batchSize)) },
        () => ({ cases: [], cost: 0 }));
    for (const [index, item] of queue.entries()) {
        const batch = batchSize === 1 ? batches[index] :
            batches.filter(b => b.cases.length < batchSize).reduce((a, b) => a.cost <= b.cost ? a : b);
        batch.cases.push(item); batch.cost += Math.max(1, previousTimes.get(item.name) || 0);
    }
    batches.sort((a, b) => b.cost - a.cost);
    let next = 0;
    let completedCases = 0;
    testInfo.onCaseProgress?.(completedCases, names.length);
    async function worker() {
        const cwd = testInfo.isolatedCwd ? createWorkspace(ROOT_DIR, `${baseName}-`) : undefined;
        while (next < batches.length) {
            const batch = batches[next++].cases;
            const workerName = `${baseName}_cases/${batch[0].index}`;
            const result = await runTest({ ...testInfo, cwd, baseName: workerName, caseWorker: true,
                minimumPassed: 0, allocatedSlots: caseWorkerSlots,
                env: { ...testInfo.env, LAMBDA_TEST_MAX_CONCURRENT: String(caseWorkerSlots) },
                runnerArgs: [...runnerArgs, ...testInfo.caseWorkerArgs, `--gtest_filter=${batch.map(c => c.name).join(':')}`] });
            let data;
            try { data = JSON.parse(fs.readFileSync(path.join(TEST_OUTPUT_DIR, `${workerName}_results.json`), 'utf8')); } catch (_) {}
            const rows = Array.isArray(data?.testsuites) ? data.testsuites.flatMap(s =>
                Array.isArray(s.testsuite) ? s.testsuite.map(tc => ({ suite: s.name, tc })) : []) : [];
            const expected = new Set(batch.map(c => c.name));
            const returned = new Map(rows.map(row => [`${row.suite}.${row.tc?.name}`, row.tc]));
            const valid = data?.tests === batch.length && rows.length === batch.length && returned.size === batch.length &&
                rows.every(row => row.tc?.status === 'RUN' && expected.has(`${row.suite}.${row.tc.name}`));
            const reportedFailure = rows.some(row => row.tc?.failures?.length);
            // a normal GTest assertion exit belongs to its case; crashes and invalid reports fail the whole batch.
            const processFailure = result.failed && (!valid || result.timedOut || result.signal ||
                result.exitCode !== 1 || !reportedFailure);
            for (const { name, index } of batch) {
                const dot = name.indexOf('.');
                const suiteName = name.slice(0, dot), caseName = name.slice(dot + 1);
                const tc = valid ? returned.get(name) : { name: caseName, classname: suiteName, time: '0s',
                    status: 'RUN', result: 'COMPLETED' };
                if (cwd) tc.workspace = cwd;
                // a missing, mismatched or crashing child fails its discovered case, even with passing JSON.
                if (!valid || processFailure) {
                    if (!Array.isArray(tc.failures) || !tc.failures.length) {
                        tc.failures = [{ failure: (result.failedTests || []).join('\n') ||
                            `expected exactly the assigned cases, including ${name}, in the worker report (see ${result.logFile})` }];
                    }
                }
                cases[index] = { suiteName, tc };
            }
            let caseLog;
            try { caseLog = fs.readFileSync(result.logFile, 'utf8'); }
            catch (error) {
                if (!result.failed) throw error;
                caseLog = (result.failedTests || []).join('\n');
            }
            fs.appendFileSync(logFile, `\n[cases ${batch.map(c => c.index + 1).join(',')}/${names.length}] ${batch.map(c => c.name).join(':')}\n${caseLog}`);
            completedCases += batch.length;
            testInfo.onCaseProgress?.(completedCases, names.length);
        }
    }
    // wait for every active child before reporting an artifact I/O failure.
    const workersDone = await Promise.allSettled(Array.from({ length: Math.min(workers, names.length) }, worker));
    const workerError = workersDone.find(result => result.status === 'rejected');
    if (workerError) throw workerError.reason;
    const suites = new Map();
    for (const { suiteName, tc } of cases) {
        if (!suites.has(suiteName)) suites.set(suiteName, { name: suiteName, testsuite: [] });
        suites.get(suiteName).testsuite.push(tc);
    }
    const failed = tc => Array.isArray(tc.failures) && tc.failures.length > 0;
    const skipped = tc => !failed(tc) && tc.result === 'SKIPPED';
    for (const suite of suites.values()) {
        suite.tests = suite.testsuite.length;
        suite.failures = suite.testsuite.filter(failed).length;
        suite.skipped = suite.testsuite.filter(skipped).length;
        suite.disabled = 0; suite.errors = 0;
        suite.time = formatSecondsForGtest(suite.testsuite.reduce((sum, tc) => sum + parseDurationMs(tc.time), 0));
    }
    fs.writeFileSync(jsonFile, JSON.stringify({ tests: cases.length,
        failures: cases.filter(row => failed(row.tc)).length,
        skipped: cases.filter(row => skipped(row.tc)).length, disabled: 0, errors: 0,
        timestamp: new Date(start).toISOString(), time: formatSecondsForGtest(Date.now() - start),
        name: 'AllTests', testsuites: [...suites.values()] }, null, 2));
    const result = parseTestResults(baseName, jsonFile, false);
    if (result.passed < testInfo.minimumPassed && !result.failed) {
        result.failed++; result.total++; result.status = '❌ FAIL';
        result.failedTests.push(`[${baseName}] expected at least ${testInfo.minimumPassed} passing tests, got ${result.passed}`);
    }
    return { ...result, logFile };
}

// ─── Result parsing ─────────────────────────────────────────────────────────────

function parseTestResults(baseName, jsonFile, timedOut, idleTimeoutMs = IDLE_TIMEOUT_MS) {
    if (timedOut) {
        return {
            passed: 0, failed: 1, total: 1,
            status: '⏰ TIMEOUT',
            failedTests: [`[${baseName}] timed out (no output for ${idleTimeoutMs / 1000}s)`],
            timedOut: true,
        };
    }

    let data;
    // Child close follows JSON writes; missing output is an integrity failure.
    try { data = JSON.parse(fs.readFileSync(jsonFile, 'utf8')); } catch (_) {}

    if (!data) {
        return {
            passed: 0, failed: 1, total: 1,
            status: '❌ ERROR',
            failedTests: [`[${baseName}] no valid JSON output`],
            timedOut: false,
        };
    }

    let passed = 0, failed = 0, total = 0;
    let partial = 0, skipped = 0;
    let failedTests = [];
    let caseTimings = [];
    let launchTimings = [];
    let capturedCaseDurationMs = 0;

    if (baseName === 'lambda_test_runner') {
        // Custom Lambda runner format
        passed = (data.summary && data.summary.passed) || 0;
        failed = (data.summary && data.summary.failed) || 0;
        total = passed + failed;
        if (Array.isArray(data.tests)) {
            failedTests = data.tests
                .filter(t => t.passed === false)
                .map(t => `[${baseName}] ${t.name}`);
        }
    } else if (
        data.summary &&
        typeof data.summary.passed === 'number' &&
        typeof data.summary.failed === 'number'
    ) {
        // Scripted test report format, e.g. the Lambda math SVG corpus
        passed = data.summary.passed;
        failed = data.summary.failed;
        total = typeof data.summary.total === 'number' ? data.summary.total : passed + failed;
        partial = data.summary.partial || 0;
        skipped = data.summary.skipped || 0;
        if (Array.isArray(data.results)) {
            failedTests = data.results
                .filter(t => t.pass === false)
                .map(t => `[${baseName}] ${t.key || t.name || t.formula || 'unnamed case'}`);
        }
    } else if (data['test-run']) {
        // Catch2 format
        const totals = data['test-run'].totals?.['test-cases'] || {};
        passed = totals.passed || 0;
        failed = totals.failed || 0;
        total = passed + failed;
    } else if (typeof data.tests === 'number') {
        // GTest format: { tests: N, failures: M, disabled: D, testsuites: [...] }
        ({ total, skipped, failed, passed } = gtestResultCounts(data));
        // Extract failed test names from testsuites
        if (Array.isArray(data.testsuites)) {
            for (const suite of data.testsuites) {
                for (const tc of (suite.testsuite || [])) {
                    // Parallel view launches carry their actual subprocess time, not assertion time.
                    const properties = Array.isArray(tc.properties) ? tc.properties.map(p => p.key) : [];
                    for (const key of new Set([...Object.keys(tc), ...properties])) {
                        const prefix = 'radiant_view_elapsed_ms_';
                        if (!key.startsWith(prefix)) continue;
                        const launch = key.slice(prefix.length);
                        const phasesFile = getTestProperty(tc, `radiant_view_phases_${launch}`);
                        let phases = {};
                        try {
                            phases = Object.fromEntries(fs.readFileSync(phasesFile, 'utf8').trim().split('\n')
                                .slice(1).map(line => { const [key, value] = line.split('\t'); return [key, Number(value)]; }));
                        } catch (_) {}
                        launchTimings.push({ test: `${suite.name}.${tc.name}`, launch,
                            duration_ms: Number(getTestProperty(tc, key)), phases,
                            log_file: getTestProperty(tc, `radiant_view_log_${launch}`), phases_file: phasesFile });
                    }
                    const capturedMs = getCapturedCaseDurationMs(tc);
                    const durationMs = capturedMs > 0 ? capturedMs : parseDurationMs(tc.time);
                    if (durationMs > 0) {
                        caseTimings.push({
                            name: `${suite.name}.${tc.name}`,
                            duration_ms: durationMs,
                        });
                        if (capturedMs > 0) capturedCaseDurationMs += capturedMs;
                    }
                    const failureCount = Array.isArray(tc.failures) ?
                        tc.failures.length : (tc.failures || 0);
                    if (failureCount > 0) {
                        failedTests.push(`[${baseName}] ${suite.name}.${tc.name}`);
                    }
                }
            }
        }
    } else if (typeof data.passed === 'number') {
        // Criterion or simple format: { passed: N, failed: M }
        passed = data.passed || 0;
        failed = data.failed || 0;
        total = passed + failed;
        // Extract failed test names if available
        if (Array.isArray(data.test_suites)) {
            for (const suite of data.test_suites) {
                for (const tc of (suite.tests || [])) {
                    if (tc.status === 'FAILED') {
                        failedTests.push(`[${baseName}] ${tc.name}`);
                    }
                }
            }
        }
    } else {
        return {
            passed: 0, failed: 1, total: 1,
            status: '⚠️ NO OUTPUT',
            failedTests: [`[${baseName}] unrecognized JSON format`],
            timedOut: false,
        };
    }

    return {
        passed, failed, total, partial, skipped,
        details: data.details || '',
        subResults: data.suites || [],
        status: failed === 0 ? '✅ PASS' : '❌ FAIL',
        failedTests,
        caseTimings: caseTimings.sort((a, b) => b.duration_ms - a.duration_ms),
        capturedCaseDurationMs,
        launchTimings: launchTimings.sort((a, b) => b.duration_ms - a.duration_ms),
        timedOut: false,
    };
}

// ─── Parallel execution with concurrency limit ─────────────────────────────────

function testWorkerSlots(testInfo) {
    const requested = Number(process.env[testInfo.workerSlotsEnv] || testInfo.workerSlots || 1);
    return Math.max(1, Math.min(MAX_CASE_CONCURRENT, Math.floor(requested) || 1));
}

async function runTimedTest(testInfo) {
    const startMs = Date.now();
    let result;
    let executableDirectory;
    try {
        if (testInfo.pinExecutables) {
            ensureDir(path.join(ROOT_DIR, 'temp'));
            executableDirectory = fs.mkdtempSync(path.join(ROOT_DIR, 'temp', `${testInfo.baseName}-executables-`));
            const executable = snapshotExecutable(testInfo.exePath,
                path.join(executableDirectory, path.basename(testInfo.exePath)));
            const viewer = snapshotExecutable(path.resolve(ROOT_DIR,
                testInfo.env?.RADIANT_TEST_EXECUTABLE || process.env.RADIANT_TEST_EXECUTABLE || 'lambda.exe'),
                path.join(executableDirectory, `${testInfo.baseName}-viewer.exe`));
            fs.writeFileSync(path.join(TEST_OUTPUT_DIR, `${testInfo.baseName}_executables.json`),
                JSON.stringify({ executable, viewer }, null, 2));
            testInfo = { ...testInfo, exePath: executable.path,
                env: { ...testInfo.env, RADIANT_TEST_EXECUTABLE: viewer.path } };
        }
        // replace suite-owned artifacts once, before any case workers start.
        for (const dir of (testInfo.artifactDirs || [])) {
            const directory = path.resolve(TEST_OUTPUT_DIR, dir);
            if (!directory.startsWith(TEST_OUTPUT_DIR + path.sep)) {
                throw new Error(`artifact directory must be inside ${TEST_OUTPUT_DIR}: ${dir}`);
            }
            fs.rmSync(directory, { recursive: true, force: true });
        }
        result = await runTest(testInfo);
    } catch (error) {
        result = { passed: 0, failed: 1, total: 1, status: '❌ ERROR', timedOut: false,
            failedTests: [`[${testInfo.baseName}] runner error: ${error.message}`] };
    } finally {
        if (executableDirectory) fs.rmSync(executableDirectory, { recursive: true, force: true });
    }
    const endMs = Date.now();
    return { ...result, startMs, endMs, durationMs: endMs - startMs, testInfo };
}

async function runAllTests(tests, labelOffset = 0, labelTotal = tests.length) {
    const results = new Map(); // baseName -> result + testInfo
    const pending = tests.map((testInfo, index) => ({ testInfo, index, slots: testWorkerSlots(testInfo) }));
    let availableSlots = MAX_CONCURRENT;
    const running = new Map();
    let heartbeat = null;

    return new Promise((resolveAll) => {
        if (!rawOutput) {
            heartbeat = setInterval(() => {
                if (running.size === 0) return;

                const now = Date.now();
                const active = [...running.values()]
                    .sort((a, b) => (now - b.startMs) - (now - a.startMs))
                    .slice(0, 5)
                    .map(entry => `${entry.baseName} ${formatDuration(now - entry.startMs)}${entry.caseProgress}`);
                console.log(`   ... still running (${running.size}): ${active.join(', ')}`);
            }, HEARTBEAT_MS);
        }

        function finishIfDone() {
            if (running.size === 0 && pending.length === 0) {
                if (heartbeat) clearInterval(heartbeat);
                resolveAll(results);
            }
        }

        function startNext() {
            // nested pools reserve slots too; backfill with smaller suites while a pool is busy.
            while (pending.length) {
                const next = pending.findIndex(entry => Math.min(entry.slots, MAX_CONCURRENT) <= availableSlots);
                if (next < 0) break;
                const { testInfo: original, index: idx, slots } = pending.splice(next, 1)[0];
                const active = { baseName: original.baseName, startMs: Date.now(), caseProgress: '' };
                const testInfo = {
                    ...original,
                    allocatedSlots: original.exclusive ? caseBudget(original) : slots,
                    onCaseProgress(completed, total) {
                        active.caseProgress = ` (${completed}/${total} cases reported)`;
                    },
                };
                const reservedSlots = Math.min(slots, MAX_CONCURRENT);
                availableSlots -= reservedSlots;
                const label = `[${labelOffset + idx + 1}/${labelTotal}]`;

                if (!rawOutput) {
                    console.log(`   ${label} Starting ${testInfo.baseName}...`);
                }

                const promise = runTimedTest(testInfo).then((result) => {
                    running.delete(promise);
                    availableSlots += reservedSlots;
                    results.set(testInfo.baseName, result);

                    if (!rawOutput) {
                        const icon = result.status.includes('PASS') ? '✓' : '✗';
                        console.log(`   ${icon} Completed ${testInfo.baseName} (${result.passed}/${result.total} passed, ${formatDuration(result.durationMs)})`);
                    }

                    startNext();
                    finishIfDone();
                });

                running.set(promise, active);
            }

            // Edge case: no tests to run
            if (tests.length === 0) {
                if (heartbeat) clearInterval(heartbeat);
                resolveAll(results);
            }
        }

        startNext();
    });
}

async function runScheduledTests(tests) {
    const regularTests = tests.filter(t => !t.exclusive);
    const exclusiveTests = tests.filter(t => t.exclusive);
    const results = await runAllTests(regularTests, 0, tests.length);

    // Run exclusive suites in separate phases so they also get progress heartbeats.
    for (const [index, testInfo] of exclusiveTests.entries()) {
        const phase = await runAllTests([testInfo], regularTests.length + index, tests.length);
        results.set(testInfo.baseName, phase.get(testInfo.baseName));
    }

    return results;
}

// ─── Display results ────────────────────────────────────────────────────────────

function displayResults(config, results, durationMs) {
    // Aggregate by suite
    const suiteMap = new Map(); // suite -> { name, tests: [{ baseName, displayName, icon, result }] }

    for (const [baseName, entry] of results) {
        const info = entry.testInfo;
        const suite = info.suite;
        if (!suiteMap.has(suite)) {
            suiteMap.set(suite, {
                displayName: getSuiteDisplayName(config, suite),
                tests: [],
            });
        }
        suiteMap.get(suite).tests.push({
            baseName,
            displayName: info.displayName,
            icon: info.icon,
            result: entry,
        });
    }

    // Ordered suite keys
    const orderedSuites = ['library', 'input', 'mir', 'lambda', 'lambda-std', 'validator', 'radiant'];
    const allSuites = [...new Set([...orderedSuites, ...suiteMap.keys()])].filter(s => suiteMap.has(s));

    let totalTests = 0, totalPassed = 0, totalFailed = 0, totalPartial = 0, totalSkipped = 0;
    const allFailedTests = [];
    const allCaseTimings = [];

    // Load input baseline results if available
    let inputResults = null;
    if (inputResultsFile) {
        try {
            inputResults = JSON.parse(fs.readFileSync(inputResultsFile, 'utf8'));
        } catch (e) {
            // ignore if file not found
        }
    }

    // Collect suite results first (need totals for JSON and report)
    const suiteResults = [];
    for (const suiteKey of allSuites) {
        const suite = suiteMap.get(suiteKey);
        let suitePassed = 0, suiteFailed = 0, suiteTotal = 0, suiteWorkMs = 0;
        let suitePartial = 0, suiteSkipped = 0;

        for (const t of suite.tests) {
            suitePassed += t.result.passed;
            suiteFailed += t.result.failed;
            suiteTotal  += t.result.total;
            suitePartial += t.result.partial || 0;
            suiteSkipped += t.result.skipped || 0;
            suiteWorkMs += t.result.durationMs || 0;
            allFailedTests.push(...t.result.failedTests);
            for (const caseTiming of (t.result.caseTimings || [])) {
                allCaseTimings.push({
                    test_binary: t.baseName,
                    test: caseTiming.name,
                    duration_ms: caseTiming.duration_ms,
                });
            }
        }

        totalTests  += suiteTotal;
        totalPassed += suitePassed;
        totalFailed += suiteFailed;
        totalPartial += suitePartial;
        totalSkipped += suiteSkipped;

        // overlapping checks contribute once to elapsed time; retain their accumulated work separately.
        const suiteDurationMs = Math.max(...suite.tests.map(t => t.result.endMs)) -
            Math.min(...suite.tests.map(t => t.result.startMs));
        suiteResults.push({ suite, suitePassed, suiteFailed, suiteTotal, suiteDurationMs, suiteWorkMs, suitePartial, suiteSkipped });
    }

    // Save summary JSON
    const summary = {
        duration_ms: durationMs,
        total_tests: totalTests,
        total_passed: totalPassed,
        total_failed: totalFailed,
        total_partial: totalPartial,
        total_skipped: totalSkipped,
        failed_test_names: allFailedTests,
        top_slow_tests: allCaseTimings
            .slice()
            .sort((a, b) => b.duration_ms - a.duration_ms)
            .slice(0, 20),
        level1_test_suites: suiteResults.map(s => ({
            name: s.suite.displayName, total: s.suiteTotal, passed: s.suitePassed, failed: s.suiteFailed,
            partial: s.suitePartial, skipped: s.suiteSkipped, duration_ms: s.suiteDurationMs,
            work_duration_ms: s.suiteWorkMs,
            status: s.suiteFailed === 0 ? '✅ PASS' : '❌ FAIL',
        })),
        level2_c_tests: [...results.entries()].map(([bn, e]) => ({
            test: bn, name: e.testInfo.displayName, suite: e.testInfo.suite,
            total: e.total, passed: e.passed, failed: e.failed,
            partial: e.partial || 0, skipped: e.skipped || 0,
            details: e.details || '', suites: e.subResults || [],
            log_file: e.logFile || '',
            duration_ms: e.durationMs || 0,
            start_ms: e.startMs,
            end_ms: e.endMs,
            worker_slots: e.testInfo.allocatedSlots || 1,
            captured_case_duration_ms: e.capturedCaseDurationMs || 0,
            launch_timings: e.launchTimings || [],
            status: e.status,
            top_slow_tests: (e.caseTimings || []).slice(0, 20),
        })),
    };

    const summaryFile = path.join(TEST_OUTPUT_DIR, 'test_summary.json');
    fs.writeFileSync(summaryFile, JSON.stringify(summary, null, 4));
    if (rawOutput) {
        console.log(`\n📁 Raw output mode - results saved to: ${TEST_OUTPUT_DIR}`);
        return { totalFailed };
    }

    // Print report
    console.log('');
    console.log(`📁 Results saved to: ${TEST_OUTPUT_DIR}`);
    console.log('   - Individual JSON results: *_results.json');
    console.log('   - Two-level summary: test_summary.json');
    console.log('==============================================================');
    console.log('🏁 TEST RESULTS BREAKDOWN');
    console.log('==============================================================');
    console.log('📊 Test Results:');

    // Print input baseline results first
    if (inputResults) {
        const ip = inputResults.total_passed;
        const if_ = inputResults.total_failed;
        const it = ip + if_;
        const inputStatus = if_ === 0 ? '✅ PASS' : '❌ FAIL';
        console.log('');
        console.log(`📥 Input Parser Tests ${inputStatus} (${ip}/${it} tests)`);
        for (let i = 0; i < inputResults.suites.length; i++) {
            const s = inputResults.suites[i];
            const st = s.passed + s.failed;
            const ss = s.failed === 0 ? '✅ PASS' : '❌ FAIL';
            const prefix = i < inputResults.suites.length - 1 ? '├─' : '└─';
            console.log(` ${prefix}${ss} (${s.passed}/${st} tests) ${s.name}`);
        }
    }

    // Print lambda/runtime suite results
    for (const { suite, suitePassed, suiteFailed, suiteTotal, suiteDurationMs } of suiteResults) {
        const suiteStatus = suiteFailed === 0 ? '✅ PASS' : '❌ FAIL';
        console.log('');
        console.log(`${suite.displayName} ${suiteStatus} (${suitePassed}/${suiteTotal} tests, ${formatDuration(suiteDurationMs)})`);

        for (const t of suite.tests) {
            console.log(` └─${t.result.status} (${t.result.passed}/${t.result.total} tests, ${formatDuration(t.result.durationMs || 0)}) ${t.displayName} (${testArtifactLabel(t.result.testInfo)})`);
            if (t.result.details) console.log(`    ${t.result.details}`);
            for (const s of (t.result.subResults || [])) {
                console.log(`    └─${s.status} ${s.name}: ${s.passed} passed, ${s.partial || 0} partial, ${s.failed} failed, ${s.skipped || 0} skipped (${formatDuration(s.duration_ms || 0)})`);
            }
        }
    }

    console.log('==============================================================');

    // Combined results including input parsers
    if (inputResults) {
        const ip = inputResults.total_passed;
        const if_ = inputResults.total_failed;
        const it = ip + if_;
        const combinedTotal = totalTests + it;
        const combinedPassed = totalPassed + ip;
        const combinedFailed = totalFailed + if_;
        console.log('📊 Combined Baseline Results (Lambda + Input):');
        console.log(`   Input Parsers:  ${ip}/${it}`);
        console.log(`   Lambda Runtime: ${totalPassed}/${totalTests}`);
        console.log('   ────────────────────────');
        console.log(`   Total Tests: ${combinedTotal}`);
        console.log(`   ✅ Passed:   ${combinedPassed}`);
        if (combinedFailed > 0) {
            console.log(`   ❌ Failed:   ${combinedFailed}`);
        }
    } else {
        console.log('📊 Overall Results:');
        console.log(`   Total Tests: ${totalTests}`);
        console.log(`   ✅ Passed:   ${totalPassed}`);
        if (totalFailed > 0) {
            console.log(`   ❌ Failed:   ${totalFailed}`);
        }
    }

    if (totalPartial) console.log(`   ⚠️  Partially Passing: ${totalPartial}`);
    if (totalSkipped) console.log(`   ⏭️  Skipped: ${totalSkipped}`);

    if (allFailedTests.length > 0) {
        console.log('');
        console.log('🔍 Failed Tests:');
        for (const name of allFailedTests) {
            console.log(`   ❌ ${name}`);
        }
    }

    if (allCaseTimings.length > 0) {
        console.log('');
        console.log('⏱️  Slowest Individual Tests:');
        const slow = allCaseTimings.slice().sort((a, b) => b.duration_ms - a.duration_ms).slice(0, 10);
        for (let i = 0; i < slow.length; i++) {
            const t = slow[i];
            console.log(`   ${String(i + 1).padStart(2, ' ')}. ${formatDuration(t.duration_ms)} ${t.test_binary}: ${t.test}`);
        }
    }

    console.log('==============================================================');

    return { totalFailed };
}

// ─── Main ───────────────────────────────────────────────────────────────────────

async function main() {
    const config = loadConfig();
    let tests = filterTests(discoverTests(config));
    if (listTests || listBuildTargets) {
        console.log(listBuildTargets
            ? [...new Set(tests.map(t => t.buildTarget).filter(Boolean))].join(' ')
            : JSON.stringify(tests, null, 2));
        return;
    }
    console.log('==============================================================');
    console.log('🧪 Lambda Test Suite Runner (Node.js)');
    console.log('==============================================================');
    console.log(`Platform: ${os.platform()} | CPUs: ${os.cpus().length} | Idle timeout: ${IDLE_TIMEOUT_MS / 1000}s (${IDLE_TIMEOUT.source})`);
    if (parallelExecution) {
        console.log(`⚡ Parallel Execution: max ${MAX_CONCURRENT} concurrent`);
    } else {
        console.log('🔄 Sequential Execution: running test suites one by one');
    }
    console.log('==============================================================');

    ensureDir(TEST_OUTPUT_DIR);

    // Discover and filter tests
    tests = scheduleTests(tests);

    if (tests.length === 0) {
        console.error('❌ No test executables found matching filters');
        process.exit(1);
    }

    console.log(`📋 Found ${tests.length} test(s)`);
    console.log('');

    // Run tests
    const startMs = Date.now();
    const results = await runScheduledTests(tests);

    // Raw output still needs the same persisted summary and final exit verdict.
    const { totalFailed } = displayResults(config, results, Date.now() - startMs);
    process.exitCode = totalFailed > 0 ? 1 : 0;
}

main().catch((err) => {
    console.error('Fatal error:', err);
    process.exit(1);
});
