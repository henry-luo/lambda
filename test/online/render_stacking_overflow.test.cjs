const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, rgb, loggedResult} = require('./render_fixture.cjs');
const {stackingOverflowCases, stackingOverflowHtml} = require('./stacking_overflow_fixtures.cjs');
const render = renderFixtures('stacking-overflow');

for (const fixture of stackingOverflowCases) {
    test('positioned stacking overflow: ' + fixture.name, async () => {
        const {image} = await render(fixture.name, stackingOverflowHtml(fixture));
        const [x,y]=fixture.point||[40,720];
        assert.deepEqual(rgb(image,x,y),fixture.clipped?[255,255,255]:[0,255,0]);
    });
}

for (const display of ['contents', 'block']) {
    test('a shadow host with display:' + display + ' stacks its fixed child in the correct context', async () => {
        const {image, log} = await render('shadow-host-' + display, `<!doctype html><style>
            body { margin: 0 }
            #host { display: ${display}; position: relative; z-index: 1 }
            #hero { position: relative; z-index: 2; width: 1200px; height: 800px; background: blue }
            </style><div id="host"><template shadowrootmode="open">
            <style>
            #panel { position: fixed; right: 20px; bottom: 20px; z-index: 10;
                width: 240px; height: 160px; background: lime }
            </style><div id="panel"></div></template></div><div id="hero"></div>
            <script>
            const host = document.getElementById('host');
            const panel = host.shadowRoot.getElementById('panel');
            const rect = panel.getBoundingClientRect();
            const hit = document.elementFromPoint(1100, 700);
            console.log('SHADOW_STACK', JSON.stringify({
                panelHit: hit === panel || hit === host, x: rect.x, y: rect.y
            }));
            </script>`);
        const flattened = display === 'contents';
        assert.deepEqual(loggedResult(log, 'SHADOW_STACK'), {
            panelHit: flattened, x: 940, y: 620
        });
        assert.deepEqual(rgb(image, 1100, 700), flattened ? [0, 255, 0] : [0, 0, 255]);
    });
}
