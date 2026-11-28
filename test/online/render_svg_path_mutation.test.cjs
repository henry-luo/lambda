const assert = require('node:assert/strict');
const {test} = require('node:test');
const {layoutCount, loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('svg-path-mutation');
const paths = ['M10 6h20v14H10Z', 'M40 6h20v14H40Z'];

function source(mode, writes) {
    const setter = mode === 'namespace' ? "ink.setAttributeNS(null, 'd', data)" : "ink.setAttribute('d', data)";
    const container = mode.startsWith('container');
    const siblingRule = `svg:has(path[d="${paths[1]}"])+#box{width:200px}`;
    const content = `<style>svg{display:block}#box{width:100px;height:20px;background:green}
        ${mode === 'selector' ? siblingRule : ''}
        ${container ? `#scope{container-type:inline-size;width:300px}
            @container (min-width:200px){#box{height:24px}${mode === 'container-selector' ? siblingRule : ''}}` : ''}
        ${mode === 'shadow-selector' ? `path[d="${paths[1]}"]{fill:blue}` : ''}</style>
        <section id="scope">
          <svg width="80" height="30" viewBox="0 0 80 30"><path id="ink" fill="red" d="${paths[0]}"/></svg>
          <div id="box"></div>
        </section>`;
    const shadow = mode.startsWith('shadow');
    return `<!doctype html><style>body{margin:0;background:white}</style>
        ${shadow ? `<div id="host"><template shadowrootmode="open">${content}</template></div>` : content}
        <script>
          const root = ${shadow ? "document.getElementById('host').shadowRoot" : 'document'};
          const ink = root.getElementById('ink'), box = root.getElementById('box');
          const paths = ${JSON.stringify(paths)};
          const geometry = [], attributes = [];
          const observer = new MutationObserver(() => {});
          observer.observe(ink, {attributes:true,attributeOldValue:true});
          const height = box.getBoundingClientRect().height;
          for (let i=0; i<${writes}; i++) {
            const data = paths[i%2];
            ${setter};
            geometry.push([ink.getBBox().x, box.getBoundingClientRect().width]);
            attributes.push(ink.getAttributeNS(null, 'd'));
          }
          const records = observer.takeRecords();
          console.log('SVG_PATH_MUTATION', JSON.stringify({height, geometry, attributes,
            names:records.map(record => record.attributeName), old:records.map(record => record.oldValue),
            targets:records.every(record => record.target === ink)}));
        </script>`;
}

for (const mode of ['attribute', 'namespace', 'selector', 'shadow', 'shadow-selector', 'container', 'container-selector']) {
    test(`SVG path data updates through ${mode}`, async () => {
        const env = {...process.env, LAYOUT_PROFILE:'1'};
        const baseline = await render(`${mode}-baseline`, source(mode, 0), env);
        const actual = await render(mode, source(mode, 10), env);
        const dependent = mode.endsWith('selector');
        const siblingSelector = mode === 'selector' || mode === 'container-selector';
        const result = loggedResult(actual.log, 'SVG_PATH_MUTATION');
        assert.equal(result.height, mode.startsWith('container') ? 24 : 20);
        assert.deepEqual(result.geometry, Array.from({length:10}, (_, i) =>
            [i%2 ? 40 : 10, siblingSelector && i%2 ? 200 : 100]));
        assert.deepEqual(result.attributes, Array.from({length:10}, (_, i) => paths[i%2]));
        assert.deepEqual(result.old, Array.from({length:10}, (_, i) => paths[i === 0 ? 0 : (i-1)%2]));
        assert.deepEqual(result.names, Array(10).fill('d'));
        assert.equal(result.targets, true);
        assert.deepEqual(rgb(actual.image, 15, 10), [255, 255, 255]);
        assert.deepEqual(rgb(actual.image, 45, 10), mode === 'shadow-selector' ? [0, 0, 255] : [255, 0, 0]);
        const before = layoutCount(baseline.log), after = layoutCount(actual.log);
        assert.ok(before > 0, 'profiling must be active');
        if (dependent) assert.ok(after > before, 'a dependent selector retains the cascade path');
        else assert.equal(after, before, 'path data changes retain HTML layout');
    });
}
