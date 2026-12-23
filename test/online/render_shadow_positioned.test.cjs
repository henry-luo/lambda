const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, loggedResult, rgb} = require('./render_fixture.cjs');
const {shadowPositionedCases, shadowPositionedHtml, shadowPositionedExpected} = require('./shadow_positioned_fixtures.cjs');
const render = renderFixtures('shadow-positioned');

for (const fixture of shadowPositionedCases) test('shadow containing block: ' + fixture.name, async () => {
    const {image, log} = await render(fixture.name, shadowPositionedHtml(fixture));
    const expected = shadowPositionedExpected(fixture);
    assert.deepEqual(loggedResult(log, 'SHADOW_POSITIONED'), expected);
    assert.deepEqual(rgb(image, expected.x + 10, expected.y + 20), [0,255,0]);
});

test('positioned slots lay out assigned and fallback content inside their own boxes', async () => {
    const {image, log} = await render('positioned-slot', `<!doctype html>
        <style>
        body { margin: 0 }
        .host { position: relative; width: 200px; height: 100px; background: black }
        .media { display: block; height: 40px; background: navy }
        .poster { display: block; width: 50px; height: 20px; background: lime }
        </style>
        <div class="host" id="direct">
            <div class="media" slot="media"></div><div class="poster" slot="poster"></div>
        </div>
        <div class="host" id="forward">
            <div class="media" slot="media"></div><div class="poster" slot="poster"></div>
        </div>
        <div class="host" id="empty"></div>
        <script>
        const markup = '<style>' +
            ':host(:not([audio])) [part~=layer]:not([part~=media-layer]) {' +
            'position:absolute;inset:0;display:flex;align-items:center;justify-content:center;background:orange}' +
            '.fallback {display:block;width:50px;height:20px;background:lime}' +
            '</style><slot name="media" part="layer media-layer"></slot>' +
            '<slot name="poster" part="layer"><span class="fallback"></span></slot>';
        function rect(element) {
            const r = element.getBoundingClientRect();
            return [r.x, r.y, r.width, r.height];
        }
        const result = {};
        for (const id of ['direct', 'forward', 'empty']) {
            const host = document.getElementById(id);
            let root = host.attachShadow({mode:'open'});
            if (id === 'forward') {
                root.innerHTML = '<div id="inner" style="position:relative;height:100%">' +
                    '<slot name="media" slot="media"></slot><slot name="poster" slot="poster"></slot></div>';
                root = root.querySelector('#inner').attachShadow({mode:'open'});
            }
            root.innerHTML = markup;
            const slot = root.querySelector('[name=poster]');
            const poster = host.querySelector('[slot=poster]') || root.querySelector('.fallback');
            result[id] = [rect(slot), rect(poster)];
        }
        console.log('SHADOW_SLOT_BOX ' + JSON.stringify(result));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SHADOW_SLOT_BOX'), {
        direct: [[0, 0, 200, 100], [75, 40, 50, 20]],
        forward: [[0, 100, 200, 100], [75, 140, 50, 20]],
        empty: [[0, 200, 200, 100], [75, 240, 50, 20]],
    });
    for (const y of [50, 150, 250]) {
        assert.deepEqual(rgb(image, 70, y), [255, 165, 0]);
        assert.deepEqual(rgb(image, 100, y), [0, 255, 0]);
    }
});
