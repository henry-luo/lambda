const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, rgb, loggedResult, layoutCount} = require('./render_fixture.cjs');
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
        window.addEventListener('load', () => {
            const scope = document.getElementById('container');
            const paint = document.getElementById('paint');
            const states = [];
            for (const [width, left] of [[80, 0], [120, 12], [80, 0]]) {
                scope.style.width = width + 'px';
                paint.style.translate = left + 'px';
                states.push([paint.getBoundingClientRect().left, getComputedStyle(paint).backgroundColor]);
            }
            paint.style.translate = '10px';
            states.push([paint.getBoundingClientRect().left, getComputedStyle(paint).backgroundColor]);
            paint.style.translate = '14px';
            states.push([paint.getBoundingClientRect().left, getComputedStyle(paint).backgroundColor]);
            console.log('SIBLING_CONTAINER_RESULT', JSON.stringify({states}));
        });</script>`,
        {...process.env, LAYOUT_DEBUG:'cache', LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'SIBLING_CONTAINER_RESULT'), {states:[
        [0, 'rgb(0, 128, 0)'], [12, 'rgb(0, 0, 255)'], [0, 'rgb(0, 128, 0)'],
        [10, 'rgb(0, 128, 0)'], [14, 'rgb(0, 128, 0)'],
    ]});
    assert.doesNotMatch(log, /mutation-fallback: reason=broad-relational-css-risk/);
    assert.equal((log.match(/retained-stage:/g) || []).length, 4);
    assert.deepEqual(rgb(image, 40, 40), [0, 128, 0]);
});

test('inactive conditional rules do not widen relational mutation scope', async () => {
    for (const [kind, inactive, active] of [
        ['media', '(min-width:1500px)', '(min-width:1000px)'],
        ['supports', '(unknown-test-property:foo)', '(display:grid)'],
    ]) for (const [condition, matches] of [[inactive, false], [active, true]]) {
        const {log} = await render(kind + '-' + matches, `<!doctype html><style>
            #paint{width:40px;height:20px}
            @${kind} ${condition}{body:has(.witness) #paint{width:80px}}
            </style><div id="paint"></div><main></main><script>
            window.addEventListener('load', () => {
                const paint = document.getElementById('paint');
                const main = document.querySelector('main');
                const width = () => paint.getBoundingClientRect().width;
                const witness = document.createElement('i');
                witness.className = 'witness';
                const widths = [width()];
                main.append(witness);
                widths.push(width());
                witness.remove();
                widths.push(width());
                console.log('CONDITIONAL_RELATIONAL_RESULT', JSON.stringify({widths}));
            });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
        assert.deepEqual(loggedResult(log, 'CONDITIONAL_RELATIONAL_RESULT'), {
            widths:[40, matches ? 80 : 40, 40],
        });
        assert.equal(/mutation-fallback: reason=broad-structural-css-risk/.test(log), matches);
    }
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
    for (const pseudo of ['focus-visible', 'focus-within']) {
        const {log} = await render('unfocused-' + pseudo, document.replace(':focus:invalid', `:${pseudo}:invalid`),
            {...process.env, LAYOUT_DEBUG:'cache'});
        assert.deepEqual(loggedResult(log, 'FOCUS_RELATIONAL_RESULT'), {
            colors: Array(3).fill('rgb(0, 128, 0)'),
        });
        assert.doesNotMatch(log, /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
    }
});

test('relational pointer selectors preserve geometry when the required state is absent', async () => {
    for (const pseudo of ['hover', 'active']) {
        for (const selector of [':' + pseudo, `:not(:${pseudo})`]) {
            const inverted = selector.startsWith(':not');
            const {log} = await render((inverted ? 'not-' : 'absent-') + pseudo, `<!doctype html><style>
                #paint { width: 80px; background: green }
                html:has(.witness${selector}) #paint { background: blue }
                </style><div id="paint"></div><script>
                const paint = document.getElementById('paint');
                window.addEventListener('load', () => {
                    const colors = [];
                    const read = () => {
                        paint.getBoundingClientRect();
                        colors.push(getComputedStyle(paint).backgroundColor);
                    };
                    const witness = document.createElement('div');
                    witness.className = 'witness';
                    document.body.append(witness);
                    read();
                    witness.remove();
                    read();
                    console.log('POINTER_RELATIONAL_SCOPE', JSON.stringify({colors}));
                });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
            assert.deepEqual(loggedResult(log, 'POINTER_RELATIONAL_SCOPE'), {
                colors:[inverted ? 'rgb(0, 0, 255)' : 'rgb(0, 128, 0)', 'rgb(0, 128, 0)'],
            });
            if (!inverted) assert.doesNotMatch(log,
                /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
        }
    }
});

test('nested relational branch uses the changed subtree to find witnesses', async () => {
    const {log} = await render('nested-relational-witness', `<!doctype html><style>
        #paint { background: green }
        #box:is(:hover, :has(.marker)) #paint { background: blue }
        </style><section id="box"><div id="paint"></div><div id="content"></div></section><script>
        const paint = document.getElementById('paint');
        const content = document.getElementById('content');
        const colors = [];
        function observe() {
            paint.getBoundingClientRect();
            colors.push(getComputedStyle(paint).backgroundColor);
        }
        window.addEventListener('load', () => {
            const unrelated = document.createElement('div');
            content.append(unrelated);
            observe();
            unrelated.remove();
            observe();
            const witness = document.createElement('div');
            witness.className = 'marker';
            content.append(witness);
            observe();
            witness.remove();
            observe();
            console.log('NESTED_WITNESS', JSON.stringify({colors}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'NESTED_WITNESS'), {
        colors: ['rgb(0, 128, 0)', 'rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)'],
    });
    assert.equal((log.match(/mutation-fallback: reason=broad-structural-css-risk/g) || []).length, 2);
});

test('unrelated child-list edits preserve sibling geometry beside a relational rule', async () => {
    const profile = async (label, rule) => {
        const {log} = await render(label, `<!doctype html><style>
            main { display: flex; flex-direction: column; width: 240px }
            section { display: grid; grid-template-columns: auto 1fr }
            #marker { width: 100px; height: 5px }
            ${rule}
            </style><div id="marker"></div><main>${'<section><div>Left</div><p>Measured text</p></section>'.repeat(8)}</main>
            <script>
            const marker = document.getElementById('marker');
            window.addEventListener('load', () => {
                const widths = [marker.offsetWidth];
                const child = document.createElement('div');
                child.textContent = 'unrelated';
                document.body.append(child);
                widths.push(marker.offsetWidth);
                child.remove();
                widths.push(marker.offsetWidth);
                console.log('CHILD_LIST_SCOPE', JSON.stringify({widths}));
            });</script>`, {...process.env, LAYOUT_PROFILE:'1'});
        assert.deepEqual(loggedResult(log, 'CHILD_LIST_SCOPE'), {widths:[100, 100, 100]});
        const misses = Array.from(log.matchAll(/intrinsic: requests=\d+ hits=\d+ misses=(\d+)/g),
            match => Number(match[1]));
        assert.equal(misses.length, 3, log);
        return misses;
    };
    const ordinary = await profile('no-relational-rule', '');
    const relational = await profile('unrelated-relational-rule', 'html:has(.witness) #marker { width: 80px }');
    assert.deepEqual(relational, ordinary);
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

test('attribute writes keep the local cascade when their relational match is unchanged', async () => {
    const {log} = await render('relational-attribute-value', `<!doctype html><style>
        #paint { width: 80px; height: 80px; background: green }
        html:has([data-panel="open"]) #paint { background: blue }
        </style><div id="panel" data-panel="closed"></div><div id="paint"></div><script>
        window.addEventListener('load', () => {
            const panel = document.getElementById('panel');
            const paint = document.getElementById('paint');
            const colors = [];
            for (const value of ['pending', 'open', 'opening', 'closed']) {
                panel.setAttribute('data-panel', value);
                paint.getBoundingClientRect();
                colors.push(getComputedStyle(paint).backgroundColor);
            }
            console.log('ATTRIBUTE_VALUE_RESULT ' + JSON.stringify({colors}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'ATTRIBUTE_VALUE_RESULT'), {
        colors: ['rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)', 'rgb(0, 128, 0)'],
    });
    assert.equal((log.match(/mutation-fallback: reason=broad-relational-css-risk/g) || []).length, 2);
});

test('an unrelated shadow stylesheet preserves the document attribute proof', async () => {
    const {log} = await render('document-attribute-with-shadow', `<!doctype html><style>
        #paint { width: 80px; background: green }
        html:has([data-panel="open"]) #paint { background: blue }
        </style><div id="panel" data-panel="closed"></div><div id="paint"></div><div id="host"></div><script>
        const panel = document.getElementById('panel');
        const paint = document.getElementById('paint');
        const host = document.getElementById('host');
        const shadow = host.attachShadow({mode:'open'});
        shadow.innerHTML = '<style>span{color:green}:host([data-theme="on"]) span{color:red}</style><span>witness</span>';
        window.addEventListener('load', () => {
            const panelColors = [];
            for (const value of ['pending', 'open', 'opening', 'closed']) {
                panel.setAttribute('data-panel', value);
                paint.getBoundingClientRect();
                panelColors.push(getComputedStyle(paint).backgroundColor);
            }
            const witness = shadow.querySelector('span');
            const shadowColors = [getComputedStyle(witness).color];
            host.setAttribute('data-theme', 'on');
            host.getBoundingClientRect();
            shadowColors.push(getComputedStyle(witness).color);
            console.log('SHADOW_ATTRIBUTE_RESULT', JSON.stringify({panelColors, shadowColors}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'SHADOW_ATTRIBUTE_RESULT'), {
        panelColors: ['rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)', 'rgb(0, 128, 0)'],
        shadowColors: ['rgb(0, 128, 0)', 'rgb(255, 0, 0)'],
    });
    assert.equal((log.match(/mutation-fallback: reason=broad-relational-css-risk/g) || []).length, 2);
    assert.match(log, /mutation-fallback: reason=shadow-style-selector/);
});

test('static adjacent witnesses only invalidate changes to their own sibling list', async () => {
    const {log} = await render('static-adjacent-witness', `<!doctype html><style>
        #anchor, #nested { width:100px;height:20px }
        #anchor:has(+ .following) { width:140px }
        #nested:has(+ .outer .flag) { width:160px }
        </style><main>
        <div id="anchor"></div><section class="following"><div id="content"></div></section>
        <div id="nested"></div><section class="outer" id="outer"></section>
        </main><script>
            window.addEventListener('load', () => {
                const anchor = document.getElementById('anchor');
                const nested = document.getElementById('nested');
                const content = document.getElementById('content');
                const outer = document.getElementById('outer');
                const spacer = document.createElement('span');
                const flags = [];
                const read = () => flags.push([anchor.offsetWidth,nested.offsetWidth]);
                read();
                content.append(spacer);
                read();
                spacer.remove();
                read();
                anchor.after(spacer);
                read();
                spacer.remove();
                read();
                spacer.className = 'flag';
                outer.append(spacer);
                read();
                spacer.remove();
                read();
                console.log('ADJACENT_WITNESS_RESULT', JSON.stringify({flags}));
            });</script>`, {...process.env, LAYOUT_DEBUG:'cache'});
    assert.deepEqual(loggedResult(log, 'ADJACENT_WITNESS_RESULT'), {
        flags:[[140,100],[140,100],[140,100],[100,100],[140,100],[140,160],[140,100]],
    });
    assert.equal((log.match(/mutation-fallback: reason=broad-structural-css-risk/g) || []).length, 4);
});

const imageSource = 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7';
for (const [attribute, beforeValue, afterValue] of [
    ['width', '1', '2'],
    ['sizes', '300px', '80px'],
    ['srcset', imageSource + ' 1x', imageSource + ' 2x'],
    ['src', imageSource, imageSource + '#second'],
]) test('image ' + attribute + ' only widens a cascade when a relational rule reads it', async () => {
    const before = JSON.stringify(beforeValue);
    const after = JSON.stringify(afterValue);
    const document = (attributeRule) => `<!doctype html><style>
        #paint { width: 80px; height: 80px; background: green }
        html:has([data-announcement-bar]) #paint { background: blue }
        ${attributeRule}
        </style><div id="paint"></div><img id="image" hidden ${attribute}=${before}><script>
        window.addEventListener('load', () => {
            const paint = document.getElementById('paint');
            paint.getBoundingClientRect();
            const image = document.getElementById('image');
            const background = () => getComputedStyle(paint).backgroundColor;
            const colors = [background()];
            image.setAttribute('${attribute}', ${after});
            colors.push(background());
            image.setAttribute('${attribute}', ${before});
            colors.push(background());
            console.log('IMAGE_ATTRIBUTE_RESULT', JSON.stringify({colors}));
        });
        </script>`;
    const options = {...process.env, LAYOUT_DEBUG:'cache'};
    const local = await render('image-' + attribute + '-local', document(''), options);
    assert.deepEqual(loggedResult(local.log, 'IMAGE_ATTRIBUTE_RESULT'), {
        colors: Array(3).fill('rgb(0, 128, 0)'),
    });
    assert.doesNotMatch(local.log, /mutation-fallback: reason=broad-(structural|relational)-css-risk/);
    const relational = await render('image-' + attribute + '-selector',
        document(`html:has(img[${attribute}=${after}]) #paint { background: blue }`), options);
    assert.deepEqual(loggedResult(relational.log, 'IMAGE_ATTRIBUTE_RESULT'), {
        colors: ['rgb(0, 128, 0)', 'rgb(0, 0, 255)', 'rgb(0, 128, 0)'],
    });
});

test('responsive image sizes retain layout while the selected resource and density stay equal', async () => {
    const svg = Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" width="100" height="30">' +
        '<rect width="100" height="30" fill="lime"/></svg>').toString('base64');
    const document = (writeSizes) => `<!doctype html><style>img{display:block}</style>
        <img id="image" srcset="data:image/svg+xml;base64,${svg} 100w" sizes="100px"><script>
        window.addEventListener('load', () => {
            const image = document.getElementById('image');
            const widths = [image.getBoundingClientRect().width], oldValues = [];
            const observer = new MutationObserver(() => {});
            observer.observe(image, {attributes: true, attributeOldValue: true});
            for (const sizes of ['(min-width: 600px) 100px, 60px', '100px']) {
                ${writeSizes ? "image.setAttribute('sizes', sizes);" : ''}
                oldValues.push(...observer.takeRecords().map(record => record.oldValue));
                widths.push(image.getBoundingClientRect().width);
            }
            image.setAttribute('sizes', '80px');
            widths.push(image.getBoundingClientRect().width);
            console.log('IMAGE_SIZE_SELECTION ' + JSON.stringify({widths, oldValues}));
        });</script>`;
    const options = {...process.env, LAYOUT_PROFILE: '1'};
    const control = await render('image-sizes-control', document(false), options);
    const equivalent = await render('image-sizes-equivalent', document(true), options);
    assert.deepEqual(loggedResult(equivalent.log, 'IMAGE_SIZE_SELECTION'), {
        widths: [100, 100, 100, 80], oldValues: ['100px', '(min-width: 600px) 100px, 60px'],
    });
    assert.ok(layoutCount(control.log) > 1);
    assert.equal(layoutCount(equivalent.log), layoutCount(control.log));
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
        @container panel (min-width:100px){#witness{width:60px;text-transform:uppercase}}
        </style><style id=dynamic></style>
        <section id=scope><div id=witness><span id=text>text</span></div></section><script>
        window.addEventListener('load',function(){
            var sheet=document.getElementById('dynamic'), witness=document.getElementById('witness');
            var text=document.getElementById('text'), widths=[], transformations=[];
            function observe() {
                widths.push(witness.offsetWidth);
                transformations.push(getComputedStyle(text).textTransform);
            }
            observe();
            sheet.textContent='#witness{color:blue}';
            observe();
            var color=getComputedStyle(witness).color;
            sheet.textContent='#scope{width:80px}';
            observe();
            sheet.textContent='#scope{container-name:other}';
            observe();
            sheet.textContent='';
            observe();
            console.log('STYLESHEET_QUERY_RESULT',JSON.stringify({widths,transformations,color}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache', LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'STYLESHEET_QUERY_RESULT'), {
        widths:[60,60,40,40,60], color:'rgb(0, 0, 255)',
        transformations:['uppercase','uppercase','none','none','uppercase'],
    });
    const layouts = Array.from(log.matchAll(/mutation-fallback: reason=stylesheet-mutation[^]*?\[LAYOUT_PROFILE\] root_total:/g));
    assert.deepEqual(layouts.map(([layout]) => (layout.match(/\[LAYOUT_PROFILE\] settle:/g) || []).length), [2, 3, 3, 3]);
});

test('an incremental container edit reads published geometry before resetting the boxes', async () => {
    const {log} = await render('incremental-container-query', `<!doctype html><style>
        #scope { container: panel / inline-size; width: 120px }
        #scope[data-edited] { color: blue }
        #scope[data-narrow] { width: 80px }
        #witness { width: 40px; height: 20px }
        @container panel (width >= 100px) { #witness { width: 60px; text-transform: uppercase } }
        </style><section id="scope"><div id="witness">Text</div></section><script>
        window.addEventListener('load', () => {
            const scope = document.getElementById('scope');
            const witness = document.getElementById('witness');
            const states = [];
            const read = () => {
                const width = witness.offsetWidth;
                const style = getComputedStyle(witness);
                states.push([width, style.textTransform, style.color]);
            };
            read();
            scope.setAttribute('data-edited', '');
            read();
            scope.setAttribute('data-narrow', '');
            read();
            scope.removeAttribute('data-narrow');
            read();
            console.log('INCREMENTAL_CONTAINER_RESULT', JSON.stringify({states}));
        });</script>`, {...process.env, LAYOUT_DEBUG:'cache', LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'INCREMENTAL_CONTAINER_RESULT'), {states:[
        [60, 'uppercase', 'rgb(0, 0, 0)'], [60, 'uppercase', 'rgb(0, 0, 255)'],
        [40, 'none', 'rgb(0, 0, 255)'], [60, 'uppercase', 'rgb(0, 0, 255)'],
    ]});
    const layouts = Array.from(log.matchAll(/\[LAYOUT_PROFILE\] mutation-flush:[^]*?\[LAYOUT_PROFILE\] root_total:/g));
    assert.deepEqual(layouts.slice(-3).map(([layout]) =>
        (layout.match(/\[LAYOUT_PROFILE\] settle:/g) || []).length), [1, 2, 2]);
});

test('an invalid container condition does not request a geometry probe', async () => {
    const {log} = await render('invalid-container-condition', `<!doctype html><style>
        #scope { container-type: inline-size; width: 120px }
        #witness { width: 40px }
        @container (fixture-unknown-feature: 100px) { #witness { width: 60px } }
        </style><section id="scope"><div id="witness"></div></section><script>
        window.addEventListener('load', () => {
            const width = document.getElementById('witness').offsetWidth;
            console.log('INVALID_CONTAINER_RESULT', JSON.stringify({width}));
        });</script>`, {...process.env, LAYOUT_PROFILE:'1'});
    assert.deepEqual(loggedResult(log, 'INVALID_CONTAINER_RESULT'), {width:40});
    assert.doesNotMatch(log, /\[LAYOUT_PROFILE\] settle:[^\n]*\bprobe=1\b/);
});
