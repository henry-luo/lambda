const {test} = require('node:test');
const assert = require('node:assert/strict');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');
const {hostCascade, expectedHostCascade} = require('./shadow_host_fixtures.cjs');

const render = renderFixtures('shadow-host');

test('shadow host styles participate in the cascade and track live scope changes', async () => {
    const {log, image} = await render('host-cascade', hostCascade);
    assert.deepEqual(loggedResult(log, 'shadow host result'), expectedHostCascade);
    assert.deepEqual(rgb(image, 25, 45), [255, 165, 0]);
    assert.deepEqual(rgb(image, 60, 45), [0, 0, 255]);
});

test('slotted rules use the originating slot and follow nested projection', async () => {
    const {image, log} = await render('projected-slots', `<!doctype html>
        <style>
        body { margin: 0 }
        .widget { display: block; height: 40px; width: 300px }
        .tile { display: block; height: 20px; color: blue }
        #nested-tile { color: blue !important }
        </style>
        <div id="direct" class="widget">
            <span id="direct-tile" class="tile" slot="media">direct</span>
            <span id="alternate" class="tile" slot="other">other</span>
        </div>
        <div id="nested" class="widget">
            <span id="nested-tile" class="tile" slot="media">nested</span>
        </div>
        <script>
        const markup = color => '<style>' +
            '#frame { width: 200px }' +
            '.tile { height: 25px }' +
            ':host(.widget) #frame > slot[name=media]::slotted(.tile) {' +
            '   width: 75%; background: orange }' +
            'slot[name=media]::slotted(.tile) { color: ' + color + ' }' +
            'slot[name=media]::slotted(.tile)::before { content: "projected" }' +
            'slot[name=other]::slotted(.tile) { width: 25% }' +
            '::slotted(slot) { opacity: .5 }' +
            '</style><div id="frame"><slot name="media"></slot><slot name="other"></slot></div>';
        const direct = document.getElementById('direct').attachShadow({mode:'open'});
        direct.innerHTML = markup('red');
        const nested = document.getElementById('nested').attachShadow({mode:'open'});
        nested.innerHTML = '<style>::slotted(.tile) { color: green !important }</style>' +
            '<div id="inner" class="widget"><slot name="media" slot="media"></slot></div>';
        nested.querySelector('#inner').attachShadow({mode:'open'}).innerHTML = markup('red !important');
        function measure(element) {
            const style = getComputedStyle(element);
            return [style.width, style.height, style.color, getComputedStyle(element, '::before').content];
        }
        const tile = document.getElementById('nested-tile');
        const first = measure(document.getElementById('direct-tile'));
        const second = measure(tile);
        const alternate = measure(document.getElementById('alternate'));
        const slotOpacity = getComputedStyle(nested.querySelector('slot')).opacity;
        tile.setAttribute('slot', 'unused');
        const moved = getComputedStyle(tile).color;
        tile.setAttribute('slot', 'media');
        console.log('slot projection result ' + JSON.stringify({
            first, second, alternate, slotOpacity, moved, restored: measure(tile)
        }));
        </script>`);
    const nested = ['150px', '20px', 'rgb(255, 0, 0)', '"projected"'];
    assert.deepEqual(loggedResult(log, 'slot projection result'), {
        first: ['150px', '20px', 'rgb(0, 0, 255)', '"projected"'],
        second: nested,
        alternate: ['50px', '20px', 'rgb(0, 0, 255)', 'none'],
        slotOpacity: '1',
        moved: 'rgb(0, 0, 255)',
        restored: nested,
    });
    assert.deepEqual(rgb(image, 143, 15), [255, 165, 0]);
    assert.deepEqual(rgb(image, 143, 55), [255, 165, 0]);
    assert.deepEqual(rgb(image, 155, 55), [255, 255, 255]);
});
