const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('shadow-flex');

test('a flex item lays out its shadow children and projects assigned light children', async () => {
    const {image, log} = await render('assigned', `<!doctype html>
        <style>
          body {margin:0;background:white}
          main {display:flex;width:80px;align-items:flex-start}
          x-item {flex:none;width:40px}
          #marker {width:10px;height:15px;background:blue}
        </style>
        <main><x-item><div slot="ink" style="width:12px;height:15px;background:green"></div>
          <div style="width:40px;height:15px;background:red"></div></x-item><div id="marker"></div></main>
        <script>
          const host = document.querySelector('x-item');
          const root = host.attachShadow({mode:'open'});
          root.innerHTML = '<section style="padding-left:4px"><slot name="ink"></slot></section>';
          const assigned = root.querySelector('slot').assignedElements()[0];
          const bounds = assigned.getBoundingClientRect();
          console.log('SHADOW_FLEX_ASSIGNED', JSON.stringify({x:bounds.x,width:bounds.width,
            height:bounds.height,marker:document.getElementById('marker').getBoundingClientRect().x}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SHADOW_FLEX_ASSIGNED'), {x: 4, width: 12, height: 15, marker: 40});
    assert.deepEqual(rgb(image, 8, 8), [0, 128, 0]);
    assert.deepEqual(rgb(image, 30, 8), [255, 255, 255]);
    assert.deepEqual(rgb(image, 45, 8), [0, 0, 255]);
});

test('a flex item sizes itself from its shadow children', async () => {
    const {image, log} = await render('intrinsic', `<!doctype html>
        <style>
          body {margin:0;background:white}
          main {display:flex;width:100px;align-items:flex-start}
          x-item {flex:none}
          #marker {width:10px;height:15px;background:blue}
        </style>
        <main><x-item><div style="width:60px;height:15px;background:red"></div></x-item><div id="marker"></div></main>
        <script>
          const host = document.querySelector('x-item');
          const root = host.attachShadow({mode:'closed'});
          root.innerHTML = '<div style="width:30px;height:15px;background:green"></div>';
          const marker = document.getElementById('marker');
          function positions() {
            return [host.getBoundingClientRect().width, marker.getBoundingClientRect().x];
          }
          const initial = positions();
          root.firstElementChild.style.width = '42px';
          console.log('SHADOW_FLEX_INTRINSIC', JSON.stringify({initial,updated:positions()}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SHADOW_FLEX_INTRINSIC'), {initial: [30, 30], updated: [42, 42]});
    assert.deepEqual(rgb(image, 37, 8), [0, 128, 0]);
    assert.deepEqual(rgb(image, 47, 8), [0, 0, 255]);
    assert.deepEqual(rgb(image, 56, 8), [255, 255, 255]);
});

test('percentage widths in a shadow tree do not use a provisional flex width', async () => {
    const {image, log} = await render('percentage', `<!doctype html>
        <style>
          body {margin:0;background:white;font-size:0}
          main {display:flex;width:200px;align-items:flex-start}
          aside {flex:none;width:40px;height:15px;background:blue}
          article {padding:0 4px}
          #definite {width:80px}
        </style>
        <main><aside></aside><article><x-search></x-search></article><aside id="marker"></aside></main>
        <div id="definite"><x-search></x-search></div>
        <script>
          const viewports = Array.from(document.querySelectorAll('x-search'), host => {
            const root = host.attachShadow({mode:'open'});
            root.innerHTML = '<div style="display:inline-block;width:100%;background:green">' +
              '<div style="width:30px;height:15px"></div></div>';
            return root.firstElementChild;
          });
          const width = element => element.getBoundingClientRect().width;
          console.log('SHADOW_FLEX_PERCENTAGE', JSON.stringify({
            article: width(document.querySelector('article')), inner: width(viewports[0]),
            marker: document.getElementById('marker').getBoundingClientRect().x,
            definite: width(viewports[1])}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SHADOW_FLEX_PERCENTAGE'), {
        article: 38, inner: 30, marker: 78, definite: 80,
    });
    assert.deepEqual(rgb(image, 52, 8), [0, 128, 0]);
    assert.deepEqual(rgb(image, 84, 8), [0, 0, 255]);
    assert.deepEqual(rgb(image, 100, 20), [255, 255, 255]);
});

for (const layout of ['flex', 'grid']) {
    test(`assigned and fallback slot children become ${layout} items`, async () => {
        const containerStyle = `display:${layout};width:80px;grid-template-columns:30px 40px`;
        const slots = '<slot name="shown"><div style="width:20px;height:15px;background:purple"></div></slot>' +
            '<slot name="hidden" style="display:none"></slot>' +
            '<slot name="fallback"><div style="display:contents"><div id="blue" ' +
            'style="width:40px;height:15px;background:blue"></div></div></slot>';
        const {image, log} = await render(`slots-${layout}`, `<!doctype html>
            <style>body {margin:0;background:white}</style>
            <x-items${layout === 'grid' ? ` style="${containerStyle}"` : ''}>
              <div slot="shown" style="width:30px;height:15px;background:green"></div>
              <div slot="hidden" id="hidden" style="width:50px;height:15px;background:red"></div>
              <div id="unassigned" style="width:50px;height:15px;background:red"></div></x-items>
            <script>
              const root = document.querySelector('x-items').attachShadow({mode:'open'});
              root.innerHTML = ${JSON.stringify(layout === 'grid' ? slots : `<div style="${containerStyle}">${slots}</div>`)};
              const shown = root.querySelector('slot[name=shown]');
              const assigned = shown.assignedElements()[0];
              const blue = root.querySelector('#blue');
              function box(node) {
                const rect = node.getBoundingClientRect();
                return [rect.x, rect.y, rect.width, rect.height];
              }
              const initial = [box(assigned), box(blue)];
              assigned.slot = 'missing';
              console.log('SHADOW_LAYOUT_SLOTS', JSON.stringify({
                initial, updated:[box(shown.firstElementChild), box(blue)],
                hidden:document.getElementById('hidden').getClientRects().length,
                unassigned:[assigned, document.getElementById('unassigned')]
                  .map(node => node.getClientRects().length)}));
            </script>`);
        assert.deepEqual(loggedResult(log, 'SHADOW_LAYOUT_SLOTS'), {
            initial: [[0, 0, 30, 15], [30, 0, 40, 15]],
            updated: [[0, 0, 20, 15], [layout === 'grid' ? 30 : 20, 0, 40, 15]],
            hidden: 0,
            unassigned: [0, 0],
        });
        assert.deepEqual(rgb(image, 15, 8), [128, 0, 128]);
        assert.deepEqual(rgb(image, 45, 8), [0, 0, 255]);
        assert.deepEqual(rgb(image, 74, 8), [255, 255, 255]);
    });
}

test('a projected space separates adjacent anonymous flex text', async () => {
    const {log} = await render('slotted-space', `<!doctype html>
        <style>
          body {margin:0;font:20px/1 monospace}
          x-text, #control, #tight {display:flex;width:120px}
          i {width:6px;height:15px;background:blue}
        </style>
        <x-text> </x-text><div id="control">A B<i></i></div><div id="tight">AB<i></i></div>
        <script>
          const root = document.querySelector('x-text').attachShadow({mode:'open'});
          root.innerHTML = 'A<slot></slot>B<i></i>';
          const left = node => node.getBoundingClientRect().left;
          console.log('SLOTTED_SPACE', JSON.stringify({
            slotted:left(root.querySelector('i')), control:left(document.querySelector('#control i')),
            tight:left(document.querySelector('#tight i'))}));
        </script>`);
    const {slotted, control, tight} = loggedResult(log, 'SLOTTED_SPACE');
    assert.ok(control - tight > 1);
    assert.ok(Math.abs(slotted - control) < 1, JSON.stringify({slotted, control, tight}));
});

test('a projected grid item resolves percentage padding from its grid area', async () => {
    const {image, log} = await render('slotted-grid-padding', `<!doctype html>
        <style>body {margin:0;background:white}</style>
        <x-grid style="display:block"><div style="width:20px;padding-left:20%">
          <b style="display:block;width:8px;height:12px;background:green"></b></div></x-grid>
        <script>
          const host = document.querySelector('x-grid');
          const root = host.attachShadow({mode:'open'});
          root.innerHTML = '<div style="display:grid;width:120px;grid-template-columns:100px"><slot></slot></div>';
          console.log('SLOTTED_GRID_PADDING', JSON.stringify({
            width:host.firstElementChild.getBoundingClientRect().width,
            contentLeft:host.querySelector('b').getBoundingClientRect().left}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SLOTTED_GRID_PADDING'), {width: 40, contentLeft: 20});
    assert.deepEqual(rgb(image, 12, 6), [255, 255, 255]);
    assert.deepEqual(rgb(image, 23, 6), [0, 128, 0]);
});

test('a flex list item measures the intrinsic width of its projected card', async () => {
    const {image, log} = await render('slotted-card-width', `<!doctype html>
        <style>body {margin:0;background:white}</style>
        <x-cards><a slot="first"><x-tile style="display:flex;width:32px;height:15px;background:green"></x-tile></a>
          <a slot="second"><x-tile style="display:flex;width:48px;height:15px;background:blue"></x-tile></a></x-cards>
        <script>
          const root = document.querySelector('x-cards').attachShadow({mode:'open'});
          root.innerHTML = '<style>ul{display:flex;gap:10px;width:86px;overflow-x:auto;scrollbar-width:none;' +
            'list-style:none;margin:0;padding:0}li{min-width:max-content}</style>' +
            '<ul><li><slot name="first"></slot></li><li><slot name="second"></slot></li></ul>';
          const slides = Array.from(root.querySelectorAll('li'), node => {
            const {left,width,height} = node.getBoundingClientRect();
            return [left,width,height];
          });
          console.log('SLOTTED_CARD_WIDTH', JSON.stringify({slides}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SLOTTED_CARD_WIDTH'), {slides: [[0, 32, 15], [42, 48, 15]]});
    assert.deepEqual(rgb(image, 22, 8), [0, 128, 0]);
    assert.deepEqual(rgb(image, 37, 8), [255, 255, 255]);
    assert.deepEqual(rgb(image, 55, 8), [0, 0, 255]);
});
