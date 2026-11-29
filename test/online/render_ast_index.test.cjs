const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('ast-index');

test('document startup indexes a large array without exhausting the native stack', async () => {
    const length = 100_000;
    const elements = '0,'.repeat(length - 1) + '99';
    const {log} = await render('array', `<!doctype html><div id="status">before</div><script>
        const cells = [${elements}];
        const target = document.getElementById('status');
        target.textContent = String(cells.length);
        console.log('LONG_AST_ARRAY', JSON.stringify({length:cells.length,
            first:cells[0], last:cells[cells.length-1], text:target.textContent}));
    </script>`);
    assert.deepEqual(loggedResult(log, 'LONG_AST_ARRAY'), {length, first: 0, last: 99, text: String(length)});
});
