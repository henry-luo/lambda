// D10.2.3: Markdown renders both Script-backed math notations.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import test from 'node:test';

const root = fileURLToPath(new URL('../../../', import.meta.url));
const exe = path.join(root, 'lambda.exe');
fs.mkdirSync(path.join(root, 'temp'), { recursive: true });
const dir = fs.mkdtempSync(path.join(root, 'temp', 'asciimath-render-'));

for (const fence of ['asciimath', 'ascii-math']) {
  test(`Markdown renders the ${fence} fence as math`, () => {
    const input = path.join(dir, `${fence}.md`);
    const output = path.join(dir, `${fence}.svg`);
    fs.writeFileSync(input, `\`\`\`${fence}\nalpha_1 + 2\n\`\`\`\n`);
    const result = spawnSync(exe, ['--no-log', 'render', input, '-o', output], {
      cwd: root, encoding: 'utf8', env: { ...process.env, LAMBDA_HOME: path.join(root, 'lmd') },
    });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    const svg = fs.readFileSync(output, 'utf8');
    assert.match(svg, /role="math"/);
    assert.match(svg, /<title>1<\/title>/);
    assert.match(svg, /<title>2<\/title>/);
    assert.ok((svg.match(/<path\b/g) || []).length >= 6);
  });
}

test('the document viewer renders both AsciiMath fences', () => {
  const events = path.join(dir, 'viewer-events.json');
  const eventResult = path.join(dir, 'viewer-result.json');
  const click = selector => ({ type: 'click', target: { selector } });
  const count = (selector, n) => ({ type: 'assert_count', target: { selector }, count: n });
  fs.writeFileSync(events, JSON.stringify({
    name: 'AsciiMath viewer preview',
    html: 'lmd/package/doc/doc_viewer.ls',
    viewport: { width: 1280, height: 1000 },
    events: [
      click('.tree-hit-__test .tree-label'),
      click('.tree-hit-__test_lambda .tree-label'),
      click('.tree-hit-__test_lambda_math .tree-label'),
      click('.tree-hit-__test_lambda_math_fixtures .tree-label'),
      click('.tree-hit-__test_lambda_math_fixtures_asciimath_viewer_md .tree-label'),
      count('.math-display-container', 2),
      count('.math-display-container .math-error', 0),
    ],
  }));
  const result = spawnSync(exe, ['--no-log', 'view', 'lmd/package/doc/doc_viewer.ls',
    '--event-file', events, '--event-result', eventResult, '--headless'], {
    cwd: root, encoding: 'utf8', env: { ...process.env, LAMBDA_HOME: path.join(root, 'lmd') },
  });
  assert.equal(result.status, 0, result.stdout + result.stderr);
  const summary = JSON.parse(fs.readFileSync(eventResult, 'utf8'));
  assert.equal(summary.result, 'PASS');
  assert.deepEqual(summary.assertions, { passed: 2, failed: 0 });
});
