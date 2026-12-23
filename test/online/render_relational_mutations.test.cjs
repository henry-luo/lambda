const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, rgb, loggedResult} = require('./render_fixture.cjs');
const {relationalMutationCases, relationalMutationHtml} = require('./relational_mutation_fixtures.cjs');
const render = renderFixtures('relational-mutations');

for (const kind of relationalMutationCases) test('relational mutation scope: ' + kind, async () => {
    const {image, log} = await render(kind, relationalMutationHtml(kind), {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'RELATIONAL_MUTATION_RESULT'), {failures:[]});
    assert.deepEqual(rgb(image, 40, 40), [0, 128, 0]);
    if (kind === 'unrelated' || kind === 'attributes' || kind.startsWith('typed-')) {
        assert.doesNotMatch(log, /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
    }
    if(kind==='prepared-unrelated')assert.equal(/mutation-fallback: reason=broad-(structural|relational)-css-risk/.test(log),false,
        'attributes prepared before insertion must preserve the inserted subtree proof');
    if (kind.startsWith('unrelated-class')) assert.doesNotMatch(log,
        /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
    if (kind.startsWith('unrelated-leading-')) assert.doesNotMatch(log,
        /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
});

test('local style writes still settle size queries beside sibling relational rules', async () => {
    const {image, log} = await render('sibling-size-query', `<!doctype html><style>
        body{margin:0}#container{container-type:inline-size;width:80px}
        #paint{height:80px;background:green}.lead:has(~ .marker){color:red}
        @container(min-width:100px){#paint{background:blue}}
        </style><div id=container><div id=paint></div></div><script>
        var scope=document.getElementById('container'),paint=document.getElementById('paint'),checks=[];
        for(var width of [80,120,80]){scope.style.width=width+'px';scope.getBoundingClientRect();
            checks.push(getComputedStyle(paint).backgroundColor===(width===120?'rgb(0, 0, 255)':'rgb(0, 128, 0)'));}
        console.log('SIBLING_CONTAINER_RESULT',JSON.stringify({checks}));</script>`,
        {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'SIBLING_CONTAINER_RESULT'), {checks:[true,true,true]});
    assert.deepEqual(rgb(image, 40, 40), [0, 128, 0]);
});

test('relational focus selectors do not invalidate unrelated startup mutations', async () => {
    const document = `<!doctype html><style>
        body { margin: 0 }
        #paint { width: 80px; height: 80px; background: green }
        html:has(:focus:invalid) #paint { background: blue }
        </style><div id="paint"></div><input id="entry" required><script>
        const paint = document.getElementById('paint');
        const entry = document.getElementById('entry');
        window.addEventListener('load', () => {
            const colors = [];
            const read = () => {
                paint.getBoundingClientRect();
                colors.push(getComputedStyle(paint).backgroundColor);
            };
            const temporary = document.createElement('div');
            document.body.appendChild(temporary);
            read();
            temporary.setAttribute('title', 'An unrelated attribute');
            read();
            temporary.remove();
            read();
            console.log('FOCUS_RELATIONAL_RESULT ' + JSON.stringify({colors}));
        });
        </script>`;
    const {log} = await render('unfocused-relational', document, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'FOCUS_RELATIONAL_RESULT'), {
        colors: Array(3).fill('rgb(0, 128, 0)'),
    });
    assert.doesNotMatch(log, /mutation-fallback: reason=broad-(structural|relational)-css-risk/);

    const focused = document.replace('            console.log', `
            entry.focus();
            read();
            entry.required = false;
            read();
            entry.required = true;
            read();
            entry.blur();
            read();
            console.log`);
    const result = await render('focused-relational', focused);
    assert.deepEqual(loggedResult(result.log, 'FOCUS_RELATIONAL_RESULT'), {
        colors: [...Array(3).fill('rgb(0, 128, 0)'), 'rgb(0, 0, 255)',
                 'rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)'],
    });
});

test('script loading attributes preserve unrelated relational witnesses', async () => {
    const {log} = await render('script-resource-attributes', `<!doctype html><style>
        #paint { width: 80px; background: green }
        html:has([data-announcement-bar]) #paint { background: blue }
        </style><div id="paint"></div><script id="payload" type="application/json">{}</script>
        <script>
        const paint = document.getElementById('paint');
        const payload = document.getElementById('payload');
        const values = [];
        function measure() {
            paint.getBoundingClientRect();
            values.push(getComputedStyle(paint).backgroundColor);
        }
        measure();
        payload.setAttribute('src', '#payload');
        document.head.appendChild(document.createElement('meta'));
        measure();
        payload.setAttribute('data-announcement-bar', '');
        measure();
        payload.removeAttribute('data-announcement-bar');
        measure();
        console.log('SCRIPT_RELATIONAL_RESULT ' + JSON.stringify({values}));
        </script>`, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'SCRIPT_RELATIONAL_RESULT'), {
        values: ['rgb(0, 128, 0)', 'rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)'],
    });
    // The script update and unrelated insertion do not widen the two cascades
    // required by adding and removing the actual selector witness.
    assert.equal((log.match(/mutation-fallback: reason=broad-(structural|relational)-css-risk/g) || []).length, 2);
});

test('image dimensions only widen a cascade when a relational rule reads them', async () => {
    const document = (dimensionRule) => `<!doctype html><style>
        #paint { width: 80px; height: 80px; background: green }
        html:has([data-announcement-bar]) #paint { background: blue }
        ${dimensionRule}
        </style><div id="paint"></div><script>
        window.addEventListener('load', () => {
            const paint = document.getElementById('paint');
            paint.getBoundingClientRect();
            const image = document.createElement('img');
            image.style.display = 'none';
            document.body.appendChild(image);
            image.setAttribute('width', '1');
            image.setAttribute('height', '1');
            const background = () => getComputedStyle(paint).backgroundColor;
            const colors = [background()];
            image.setAttribute('width', '2');
            colors.push(background());
            image.setAttribute('width', '1');
            colors.push(background());
            console.log('IMAGE_DIMENSION_RESULT', JSON.stringify({colors}));
        });
        </script>`;
    const options = {...process.env, LAYOUT_DEBUG:'cache'};
    const local = await render('image-dimension-local', document(''), options);
    assert.deepEqual(loggedResult(local.log, 'IMAGE_DIMENSION_RESULT'), {
        colors: Array(3).fill('rgb(0, 128, 0)'),
    });
    assert.doesNotMatch(local.log, /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
    const relational = await render('image-dimension-selector',
        document('html:has(img[width="2"]) #paint { background: blue }'), options);
    assert.deepEqual(loggedResult(relational.log, 'IMAGE_DIMENSION_RESULT'), {
        colors: ['rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)'],
    });
});

test('unrelated document metadata edits retain the body geometry', async () => {
    const {log} = await render('head-mutations', `<!doctype html>
        <head><style>
        #paint { width: 80px; height: 20px }
        html:has([data-marker]) #paint { width: 120px }
        </style></head><div id="paint"></div>
        <script>
        const paint = document.getElementById('paint');
        const panel = document.head;
        const child = document.createElement('title');
        const widths = [paint.offsetWidth];
        panel.appendChild(child);
        widths.push(paint.offsetWidth);
        child.textContent = 'hidden copy';
        widths.push(paint.offsetWidth);
        child.setAttribute('data-marker', '');
        widths.push(paint.offsetWidth);
        child.removeAttribute('data-marker');
        widths.push(paint.offsetWidth);
        child.remove();
        widths.push(paint.offsetWidth);
        console.log('HIDDEN_MUTATION_RESULT ' + JSON.stringify({widths}));
        </script>`, {...process.env, LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'HIDDEN_MUTATION_RESULT'), {
        widths: [80, 80, 80, 120, 80, 80],
    });
    assert.equal((log.match(/retained-stage:/g) || []).length, 3);
});

test('a broad stylesheet rebuild retains its starting container measurements', async () => {
    const {log} = await render('stylesheet-container-query', `<!doctype html><style>
        #scope{container:panel / inline-size;width:120px}
        #witness{width:40px;height:20px}
        @container panel (min-width:100px){#witness{width:60px}}
        </style><style id=dynamic></style>
        <section id=scope><div id=witness></div></section><script>
        window.addEventListener('load',function(){
            var sheet=document.getElementById('dynamic'), witness=document.getElementById('witness');
            var widths=[witness.offsetWidth];
            sheet.textContent='#witness{color:blue}';
            widths.push(witness.offsetWidth);
            var color=getComputedStyle(witness).color;
            sheet.textContent='#scope{width:80px}';
            widths.push(witness.offsetWidth);
            sheet.textContent='#scope{container-name:other}';
            widths.push(witness.offsetWidth);
            sheet.textContent='';
            widths.push(witness.offsetWidth);
            console.log('STYLESHEET_QUERY_RESULT',JSON.stringify({widths,color}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache', LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'STYLESHEET_QUERY_RESULT'), {
        widths:[60,60,40,40,60], color:'rgb(0, 0, 255)',
    });
    const layouts = Array.from(log.matchAll(/mutation-fallback: reason=stylesheet-mutation[^]*?\[LAYOUT_PROFILE\] root_total:/g));
    assert.deepEqual(layouts.map(([layout]) => (layout.match(/\[LAYOUT_PROFILE\] settle:/g) || []).length), [2, 3, 3, 3]);
});
