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

test('reading scroll methods and similarly named properties does not commit geometry', async () => {
    function fixture(readProperties) {
        return `<!doctype html><div id="box" style="width:100px;height:20px;overflow:auto"></div><script>
            const box = document.getElementById('box');
            window.addEventListener('load', () => {
                const reads = [];
                box.clientState = 'ready';
                for (let width = 101; width <= 106; width++) {
                    box.style.width = width + 'px';
                    ${readProperties ? `reads.push([typeof box.scrollIntoView, typeof box.scrollTo,
                        box.clientState, typeof box.scrollUndefined]);` : ''}
                }
                console.log('SCROLL_MEMBER_RESULT', JSON.stringify({reads, width:box.clientWidth}));
            });</script>`;
    }
    const control = await render('scroll-method-control', fixture(false), env);
    const read = await render('scroll-method-read', fixture(true), env);
    assert.deepEqual(loggedResult(read.log, 'SCROLL_MEMBER_RESULT'), {
        reads:Array.from({length:6}, () => ['function','function','ready','undefined']), width:106,
    });
    assert.equal(layoutCount(read.log), layoutCount(control.log));
});

test('changing an existing blur retains geometry and paints the new spread', async () => {
    function fixture(animate) {
        return `<!doctype html><style>body{margin:0;background:white}
            #box{margin:40px;width:70px;height:50px;background:red;filter:blur(${animate ? 1 : 7}px)}
            #child{width:25px;height:20px;background:blue}
            </style><div id="box"><div id="child"></div></div><script>
            const box = document.getElementById('box');
            const child = document.getElementById('child');
            window.addEventListener('load', () => {
                const dimensions = [];
                ${animate ? `for (let blur = 2; blur <= 7; blur++) {
                    box.style.filter = 'blur(' + blur + 'px)';
                    dimensions.push([box.offsetWidth,child.getBoundingClientRect().left]);
                }` : ''}
                console.log('BLUR_PAINT_RESULT', JSON.stringify({dimensions}));
            });</script>`;
    }
    const control = await render('blur-control', fixture(false), env);
    const animated = await render('blur-write', fixture(true), env);
    assert.deepEqual(loggedResult(animated.log, 'BLUR_PAINT_RESULT').dimensions,
        Array.from({length:6}, () => [70,40]));
    assert.deepEqual(animated.image.data, control.image.data);
    assert.equal(layoutCount(animated.log), layoutCount(control.log));
});

test('detached geometry reads do not flush pending document layout', async () => {
    function detachedSource(readDetached) {
        return `<!doctype html><div id="visible" style="width:100px"></div><script>
            const visible = document.getElementById('visible');
            const detached = document.createElement('div');
            detached.style.cssText = 'width:60px;border-top:3px solid';
            window.addEventListener('load', () => {
                const empty = [];
                visible.getBoundingClientRect();
                for (let width = 101; width <= 106; width++) {
                    visible.style.width = width + 'px';
                    ${readDetached ? `empty.push([detached.getBoundingClientRect().width,
                        detached.getClientRects().length, detached.offsetWidth, detached.clientTop]);` : ''}
                }
                document.body.append(detached);
                const attached = [detached.getBoundingClientRect().width, detached.clientTop];
                detached.remove();
                empty.push([detached.getBoundingClientRect().width,
                    detached.getClientRects().length, detached.offsetWidth, detached.clientTop]);
                console.log('DETACHED_GEOMETRY', JSON.stringify({empty, attached,
                    finalWidth:visible.getBoundingClientRect().width}));
            });</script>`;
    }

    const control = await render('detached-layout-control', detachedSource(false), env);
    const read = await render('detached-layout-read', detachedSource(true), env);
    assert.deepEqual(loggedResult(read.log, 'DETACHED_GEOMETRY'), {
        empty: Array.from({length:7}, () => [0, 0, 0, 0]), attached: [60, 3], finalWidth: 106,
    });
    assert.equal(layoutCount(read.log), layoutCount(control.log));
});

test('reads of unchanged none transforms do not flush unrelated layout', async () => {
    function transformSource(readTransform) {
        return `<!doctype html><style>#target{width:100px;height:20px;transform:none}</style>
            <div id="target"></div><div id="variable"></div><script>
            const target = document.getElementById('target');
            const variable = document.getElementById('variable');
            window.addEventListener('load', () => {
                const values = [];
                target.getBoundingClientRect();
                for (let width = 101; width <= 106; width++) {
                    variable.style.width = width + 'px';
                    ${readTransform ? `const style = getComputedStyle(target);
                        values.push([style.transform, style.translate, style.rotate, style.scale]);` : ''}
                }
                target.style.transform = 'translateX(50%)';
                target.style.width = '120px';
                console.log('TRANSFORM_GEOMETRY', JSON.stringify({values,
                    translated: getComputedStyle(target).transform,
                    finalWidth: variable.getBoundingClientRect().width}));
            });</script>`;
    }

    const control = await render('none-transform-control', transformSource(false), env);
    const read = await render('none-transform-read', transformSource(true), env);
    assert.deepEqual(loggedResult(read.log, 'TRANSFORM_GEOMETRY'), {
        values: Array.from({length:6}, () => ['none', 'none', 'none', 'none']),
        translated: 'matrix(1, 0, 0, 1, 60, 0)', finalWidth: 106,
    });
    assert.equal(layoutCount(read.log), layoutCount(control.log));
});

test('a color transition leaves retained transform geometry usable', async () => {
    function transformWrites(transition) {
        return `<!doctype html><style>
            body{margin:0} #target{width:100px;height:20px;transform:translateX(1px);${transition}}
            </style><div id="target"></div><script>
            window.addEventListener('load', () => {
                const target = document.getElementById('target');
                const positions = [target.getBoundingClientRect().x];
                for (let x = 2; x <= 7; x++) {
                    target.style.transform = 'translateX(' + x + 'px)';
                    positions.push(target.getBoundingClientRect().x);
                }
                console.log('TRANSITION_GEOMETRY', JSON.stringify({positions}));
            });</script>`;
    }

    const control = await render('transform-writes', transformWrites(''), env);
    const read = await render('unrelated-transition', transformWrites('transition:color 1s'), env);
    for (const result of [control, read]) {
        assert.deepEqual(loggedResult(result.log, 'TRANSITION_GEOMETRY'), {positions:[1,2,3,4,5,6,7]});
    }
    assert.equal(layoutCount(read.log), layoutCount(control.log));
});
