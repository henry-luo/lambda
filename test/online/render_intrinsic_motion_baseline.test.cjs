const {test} = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const {pathToFileURL} = require('node:url');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');
const render = renderFixtures('intrinsic-motion-baseline');

test('nested flex intrinsic height uses shaped text advances', async () => {
    const font = pathToFileURL(path.join(__dirname,
        '../../radiant/test/fixtures/fonts/cmunrm.woff2')).href;
    const {log} = await render('shaped-flex-height', `<!doctype html><style>
        @font-face { font-family:Fixture; src:url("${font}") }
        body { margin:0; font:18px/20px Fixture,serif }
        .strip { display:flex; overflow:hidden }
        .item { display:flex; flex:none; align-items:center; padding-block:3px }
        .transformed { transform:translateX(0) }
        .narrow { width:50px }
        </style>
        <div id="plain" class="strip"><div class="item"><span>office office</span></div></div>
        <div id="paint" class="strip"><div class="item transformed"><span>office office</span></div></div>
        <div id="wrapped" class="strip"><div class="item transformed narrow"><span>office office</span></div></div>
        <script>window.addEventListener('load', () => {
            const heights = Object.fromEntries(['plain', 'paint', 'wrapped'].map(id => {
                const strip = document.getElementById(id);
                const h = element => element.getBoundingClientRect().height;
                return [id, [h(strip), h(strip.querySelector('span'))]];
            }));
            console.log('SHAPED_FLEX_HEIGHT ' + JSON.stringify(heights));
        });</script>`);
    assert.deepEqual(loggedResult(log, 'SHAPED_FLEX_HEIGHT'), {
        plain: [26, 20], paint: [26, 20], wrapped: [46, 40],
    });
});

test('inset transitions keep percentage endpoints through the positioned solve', async () => {
    const {log} = await render('inset-percentage-terms', `<!doctype html><style>
        body { margin:0 }
        #stable { position:fixed; top:50%; left:50%; width:80px; height:80px;
            background:blue; transition:top 1s linear, left 1s linear }
        #stable.changed { background:green }
        #mixed { position:fixed; top:40px; width:30px; height:30px;
            transition:top 1s linear -.5s }
        </style><div id="stable"></div><div id="mixed"></div><script>
        const stable = document.getElementById('stable');
        const mixed = document.getElementById('mixed');
        const initial = stable.getBoundingClientRect().y;
        mixed.getBoundingClientRect();
        stable.classList.add('changed');
        mixed.style.top = '50%';
        console.log('INSET_SAMPLE ' + JSON.stringify({initial,
            stable: stable.getBoundingClientRect().y, mixed: mixed.getBoundingClientRect().y}));
        </script>`);
    const sample = loggedResult(log, 'INSET_SAMPLE');
    assert.equal(sample.initial, 400);
    assert.equal(sample.stable, 400);
    assert.ok(Math.abs(sample.mixed - 220) < 1, `midpoint of 40px and 50%: ${sample.mixed}`);
});

for (const position of ['relative', 'absolute']) {
    test(`${position} document root resolves animated insets against the viewport`, async () => {
        const {log} = await render(`animated-${position}-root`, `<!doctype html><style>
            html { position:${position}; animation:offset 1s linear -.5s both paused }
            body { margin:0 }
            @keyframes offset { from { top:10%; left:4% } to { top:30%; left:10px } }
            </style><div>Root</div><script>
            const {x, y} = document.documentElement.getBoundingClientRect();
            console.log('ROOT_INSET ' + JSON.stringify({x, y}));
            </script>`);
        assert.deepEqual(loggedResult(log, 'ROOT_INSET'), {x: 29, y: 160});
    });
}

for (const display of ['block', 'flex', 'grid']) {
    for (const ending of ['implicit', 'explicit', 'authored-opacity', 'variable-opacity', 'inherited-opacity']) {
        test(`intrinsic ${display} sizing preserves ${ending} animation baseline`, async () => {
            const half = ending === 'authored-opacity' || ending === 'variable-opacity';
            const inherited = ending === 'inherited-opacity';
            const source = `<!doctype html><style>
body{margin:0;background:red}main{display:${display};flex-direction:column;width:300px}
section{position:relative;overflow:hidden;${inherited ? 'opacity:.5' : ''}}
#box{width:300px;height:200px;background:lime;
${inherited ? 'opacity:inherit;' : ending === 'variable-opacity' ? '--fade-opacity:50%;opacity:var(--fade-opacity);' : half ? 'opacity:.5;' : ''}
animation:.7s linear 50ms both fade}
@keyframes fade{from{opacity:0}${ending === 'explicit' ? 'to{opacity:1}' : ''}}
</style><main><section><div id="box"></div></section></main>`;
            const {image} = await render(`${display}-${ending}`, source,
                {...process.env, LAMBDA_POST_LOAD_SETTLE_MS: '1000'});
            const actual = rgb(image, 50, 50);
            const expected = inherited ? [191, 64, 0] : half ? [128, 128, 0] : [0, 255, 0];
            assert.ok(actual.every((value, index) => Math.abs(value - expected[index]) <= 1),
                `completed fade: ${actual}, expected ${expected}`);
        });
    }
}
