const {test}=require('node:test'),assert=require('node:assert/strict');
const {renderFixtures,rgb,layoutCount,loggedResult}=require('./render_fixture.cjs');
const {fixtures,fixtureHtml}=require('./canvas_transform_fixtures.cjs');
const render=renderFixtures('canvas-transform');
for(const [index,f]of fixtures.entries())test(f.name,async()=>{const {image,log}=await render('matrix-'+index,fixtureHtml(f));if(f.log)assert(log.includes(f.log),log.slice(-1600));for(const [x,y,color]of f.pixels)assert.deepEqual(rgb(image,x,y),color,`${f.name}: ${x},${y}`);});

test('asynchronous canvas painting preserves layout and does not mutate attributes', async () => {
    const source = (draw) => `<!doctype html><style>
        body { margin: 0; background: white }
        .row { display: flex }
        .sibling { width: 90px; height: 40px; background: blue }
        canvas { display: block }
    </style><div class="row"><canvas width="60" height="40"></canvas><div class="sibling"></div></div>
    <script>
        const canvas = document.querySelector('canvas');
        const sibling = document.querySelector('.sibling');
        const context = canvas.getContext('2d');
        const attributes = [];
        new MutationObserver(records => attributes.push(...records.map(record => record.attributeName)))
            .observe(canvas, {attributes: true});
        const geometry = () => [canvas.getBoundingClientRect().width, sibling.getBoundingClientRect().width];
        const before = geometry();
        for (let index = 0; index < 4; index++) setTimeout(() => {
            ${draw ? `context.clearRect(0, 0, 60, 40);
            context.fillStyle = 'lime';
            context.fillRect(index * 5, 0, 20, 40);` : ''}
        }, (index + 1) * 25);
        setTimeout(() => console.log('CANVAS_PAINT_CHECK ' + JSON.stringify({
            before, after: geometry(), attributes,
        })), 150);
    </script>`;
    const env = {...process.env, LAYOUT_PROFILE: '1', LAMBDA_POST_LOAD_SETTLE_MS: '300'};
    const control = await render('canvas-paint-control', source(false), env);
    const painted = await render('canvas-paint-frames', source(true), env);
    assert.deepEqual(rgb(painted.image, 25, 20), [0, 255, 0]);
    assert.deepEqual(rgb(painted.image, 5, 20), [255, 255, 255]);
    assert.ok(layoutCount(control.log) > 0);
    assert.equal(layoutCount(painted.log), layoutCount(control.log));
    assert.deepEqual(loggedResult(painted.log, 'CANVAS_PAINT_CHECK'), {
        before: [60, 90], after: [60, 90], attributes: [],
    });
});
