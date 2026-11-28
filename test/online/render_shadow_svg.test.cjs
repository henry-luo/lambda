const assert = require('node:assert/strict');
const {test} = require('node:test');
const {renderFixtures, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('shadow-svg');

test('SVG shapes paint in light DOM and in nested open and closed shadow roots', async () => {
    const {image} = await render('shape', `<!doctype html>
        <style>body { margin:0; background:white } svg, x-icon { display:block }</style>
        <svg width="20" height="20"><rect width="20" height="20" fill="red"/></svg>
        <x-icon></x-icon>
        <template id="icon"><svg width="20" height="20" viewBox="0 0 20 20" style="display:block">
          <path d="M0 0H20V20H0Z" fill="green"/>
        </svg></template>
        <script>
          const root = document.querySelector('x-icon').attachShadow({mode:'open'});
          root.append(document.importNode(document.querySelector('#icon').content, true));
          const child = document.createElement('x-icon');
          child.style.display = 'block';
          root.append(child);
          child.attachShadow({mode:'closed'}).innerHTML =
            '<svg width="20" height="20" style="display:block"><rect width="20" height="20" fill="blue"/></svg>';
        </script>`);
    assert.deepEqual(rgb(image, 10, 10), [255, 0, 0]);
    assert.deepEqual(rgb(image, 10, 30), [0, 128, 0]);
    assert.deepEqual(rgb(image, 10, 50), [0, 0, 255]);
});

test('same-document SVG references stay in the referencing shadow tree', async () => {
    const {image} = await render('references', `<!doctype html>
        <style>body { margin:0; background:white } svg, x-icon { display:block }</style>
        <svg width="20" height="20"><defs>
          <rect id="shared" width="20" height="20" fill="red"/>
          <rect id="outside" width="20" height="20" fill="blue"/>
        </defs><use href="#shared"/></svg>
        <x-icon></x-icon>
        <script>
          document.querySelector('x-icon').attachShadow({mode:'open'}).innerHTML =
            '<svg width="0" height="0"><defs>' +
            '<rect id="shared" width="20" height="20" fill="green"/>' +
            '</defs></svg>' +
            '<svg width="20" height="20"><use href="#shared"/></svg>' +
            '<svg width="20" height="20"><use href="#outside"/></svg>';
        </script>`);
    assert.deepEqual(rgb(image, 10, 10), [255, 0, 0]);
    assert.deepEqual(rgb(image, 10, 30), [0, 128, 0]);
    assert.deepEqual(rgb(image, 10, 50), [255, 255, 255]);
});
