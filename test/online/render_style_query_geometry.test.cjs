const assert = require('node:assert/strict');
const {test} = require('node:test');
const {layoutCount, loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('style-query-geometry');
const env = {...process.env, LAYOUT_PROFILE:'1'};

function source(queries, edits = false) {
    return `<!doctype html><style>
      #hidden{display:none} #leaf{display:inline-block;color:blue;font-size:19px;width:42px}
      #leaf.changed{color:red;width:64px}
      #measure{width:100px;height:20px} body:has(#leaf.changed) #measure{width:180px}
    </style><div id="hidden"><span id="leaf">leaf</span></div><div id="measure"></div>
    <script>
      const leaf = document.getElementById('leaf'), measure = document.getElementById('measure');
      const width = () => measure.getBoundingClientRect().width;
      const widths = [width()], values = [];
      for (let i=0; i<8; i++) {
        ${edits ? "leaf.className = i%2 ? 'changed' : '';" : ''}
        ${queries ? `const style = getComputedStyle(leaf);
          values.push([style.color,style.display,style.fontSize]);` : ''}
        widths.push(width());
      }
      ${edits ? "document.getElementById('hidden').style.display = 'block';" : ''}
      console.log('STYLE_QUERY_GEOMETRY', JSON.stringify({widths,values,
        leafWidth:leaf.getBoundingClientRect().width}));
    </script>`;
}

test('read-only style queries under display none retain published geometry', async () => {
    const baseline = await render('geometry', source(false), env);
    const read = await render('read-style', source(true), env);
    assert.deepEqual(loggedResult(read.log, 'STYLE_QUERY_GEOMETRY'), {
        widths:Array(9).fill(100), leafWidth:0,
        values:Array.from({length:8}, () => ['rgb(0, 0, 255)','inline-block','19px']),
    });
    assert.ok(layoutCount(baseline.log) > 0);
    assert.equal(layoutCount(read.log), layoutCount(baseline.log));
});

test('style queries retain invalidation for a hidden descendant used by a visible selector', async () => {
    const {log} = await render('edit-style', source(true, true), env);
    const {widths, values, leafWidth} = loggedResult(log, 'STYLE_QUERY_GEOMETRY');
    assert.deepEqual(widths, [100, ...Array.from({length:8}, (_, i) => i%2 ? 180 : 100)]);
    assert.deepEqual(values, Array.from({length:8}, (_, i) =>
        [i%2 ? 'rgb(255, 0, 0)' : 'rgb(0, 0, 255)', 'inline-block', '19px']));
    assert.equal(leafWidth, 64);
});
