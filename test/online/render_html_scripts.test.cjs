const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, rgb, loggedResult} = require('./render_fixture.cjs');

const render = renderFixtures('html-scripts');

test('script reflection and element insertion are callable through native descriptors', async () => {
    const {log} = await render('script-prototypes', `<!doctype html><body>
        <script id="anchor">
            const current = document.currentScript;
            const script = document.createElement('script');
            const type = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, 'type');
            const asyncFlag = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, 'async');
            const defer = Object.getOwnPropertyDescriptor(HTMLScriptElement.prototype, 'defer');
            const insert = Object.getOwnPropertyDescriptor(Element.prototype, 'insertAdjacentElement');
            const checks = {descriptors: !!(type && asyncFlag && defer && insert)};
            if (checks.descriptors) {
                checks.initial = type.get.call(script) === '' && asyncFlag.get.call(script) &&
                    !asyncFlag.get.call(current) && !defer.get.call(script);
                type.set.call(script, {toString() { return 'text/plain'; }});
                asyncFlag.set.call(script, false);
                defer.set.call(script, true);
                checks.reflected = script.type === 'text/plain' && !script.async &&
                    !script.hasAttribute('async') && script.hasAttribute('defer') && script.defer;
                script.text = 'window.unexpectedScript = true';
                checks.inserted = insert.value.call(current, 'afterend', script) === script &&
                    script.previousElementSibling === current && !window.unexpectedScript;
                try { type.get.call(document.body); }
                catch (error) { checks.scriptBrand = error.name === 'TypeError'; }
                try { insert.value.call(document, 'beforeend', script); }
                catch (error) { checks.elementBrand = error.name === 'TypeError'; }
            }
            console.log('SCRIPT_PROTOTYPES', JSON.stringify(checks));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SCRIPT_PROTOTYPES'), {
        descriptors:true, initial:true, reflected:true, inserted:true, scriptBrand:true, elementBrand:true,
    });
});

test('resource handler descriptors share the element event listener slot', async () => {
    const {log} = await render('resource-handler-prototypes', `<!doctype html><body>
        <script>
            const checks = {};
            const load = Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'onload');
            const error = Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'onerror');
            checks.descriptors = !!(load && error);
            if (checks.descriptors) {
                window.handlerCalls = [];
                const script = document.createElement('script');
                checks.initial = script.onload === null && error.get.call(script) === null;
                script.addEventListener('load', () => handlerCalls.push('before'));
                load.set.call(script, () => handlerCalls.push('replaced'));
                script.addEventListener('load', () => handlerCalls.push('after'));
                const handler = event => handlerCalls.push(event.currentTarget === script ? 'load' : 'wrong target');
                script.onload = handler;
                checks.identity = load.get.call(script) === handler && !Object.hasOwn(script, 'onload');
                script.dispatchEvent(new Event('load'));
                script.onload = 1;
                checks.cleared = script.onload === null;
                script.dispatchEvent(new Event('load'));
                script.setAttribute('onerror', "handlerCalls.push('inline')");
                checks.inline = typeof error.get.call(script) === 'function' && !Object.hasOwn(script, 'onerror');
                script.dispatchEvent(new Event('error'));
                script.removeAttribute('onerror');
                checks.removed = error.get.call(script) === null;
                script.dispatchEvent(new Event('error'));
                checks.calls = handlerCalls;
                try { load.set.call({}, handler); }
                catch (exception) { checks.brand = exception.name === 'TypeError'; }
            }
            console.log('RESOURCE_HANDLER_PROTOTYPES', JSON.stringify(checks));
        </script>`);
    assert.deepEqual(loggedResult(log, 'RESOURCE_HANDLER_PROTOTYPES'), {
        descriptors:true, initial:true, identity:true, cleared:true, inline:true, removed:true, brand:true,
        calls:['before', 'load', 'after', 'before', 'after', 'inline'],
    });
});

test('JSON-LD data blocks retain their authored text in document and fragment DOMs', async () => {
    const data = '{ "headline": "A < B &amp; C",  "score": 1e0 }';
    const block = `<script type="application/ld+json">${data}</script>`;
    const {log} = await render('json-ld-raw-text', `<!doctype html><body>
        ${block}
        <script>
            const source = '<script type="application/ld+json">' + ${JSON.stringify(data)} + '<' + '/script>';
            const parsed = new DOMParser().parseFromString(source, 'text/html');
            const fragmentHost = document.createElement('div');
            fragmentHost.innerHTML = source;
            const scripts = [document.body.firstElementChild, parsed.querySelector('script'),
                             fragmentHost.firstElementChild];
            const values = scripts.map(node => [node.textContent, node.text, node.childNodes.length,
                node.firstChild && node.firstChild.nodeType, node.firstChild && node.firstChild.data]);
            console.log('SCRIPT_DATA_TEXT ' + JSON.stringify({values}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'SCRIPT_DATA_TEXT'), {
        values: Array.from({length: 3}, () => [data, data, 1, 3, data]),
    });
});

test('inserted classic scripts run synchronously with their own currentScript', async () => {
    const {image, log} = await render('dynamic-inline', `<!doctype html>
        <div id="result" style="width:20px;height:20px;background:red"></div>
        <script id="driver">
            window.scriptOrder = [];
            window.scriptCount = 0;
            const outer = document.currentScript;
            const script = document.createElement('script');
            script.id = 'inserted';
            script.text = "window.scriptCount++; window.scriptOrder.push(document.currentScript.id);" +
                "queueMicrotask(() => window.scriptOrder.push('microtask'));";
            window.scriptOrder.push('before');
            document.head.appendChild(script);
            const restored = document.currentScript === outer && outer.id === 'driver';
            window.scriptOrder.push('after');
            const synchronous = window.scriptOrder.join(',') === 'before,inserted,after';
            document.body.appendChild(script);
            document.body.appendChild(script.cloneNode(true));
            Promise.resolve().then(() => {
                const valid = restored && synchronous && window.scriptCount === 1 &&
                    window.scriptOrder.join(',') === 'before,inserted,after,microtask';
                if (valid) document.getElementById('result').style.background = 'green';
                else console.error('Dynamic inline failed', restored, synchronous, window.scriptCount, window.scriptOrder.join(','));
            });
        </script>`);
    assert.deepEqual(rgb(image, 10, 10), [0, 128, 0], log.split('\n')
        .filter(line => /Dynamic inline failed|exception/.test(line)).join('\n'));
});

test('script preparation respects atomic insertion, source changes and inert markup', async () => {
    const {image, log} = await render('script-preparation', `<!doctype html>
        <div id="result" style="width:20px;height:20px;background:red"></div><div id="host"></div>
        <script id="parser-empty"></script>
        <script>
            window.scriptOrder = [];
            function make(id, text) {
                const script = document.createElement('script');
                script.id = id;
                script.textContent = text;
                return script;
            }
            const first = make('first', "const pending = document.getElementById('later');" +
                "window.scriptOrder.push(pending.isConnected ? 'connected' : 'detached'); pending.remove();");
            const later = make('later', "window.scriptOrder.push('later');");
            document.body.append(first, later);
            const removedBeforePreparation = window.scriptOrder.join(',') === 'connected' && !later.isConnected;
            document.body.appendChild(later);
            const empty = make('empty', '');
            document.head.appendChild(empty);
            empty.appendChild(document.createTextNode("window.scriptOrder.push('filled');"));
            document.getElementById('parser-empty').textContent = "window.scriptOrder.push('parser-filled');";
            const inert = document.createElement('div');
            inert.innerHTML = '<script>window.scriptOrder.push("inert");<' + '/script>';
            document.head.appendChild(inert.firstElementChild);
            const unsupported = make('plain', "window.scriptOrder.push('plain');");
            unsupported.type = 'text/plain';
            document.head.appendChild(unsupported);
            const detached = make('detached', "window.scriptOrder.push('clone');");
            document.body.appendChild(detached.cloneNode(true));
            const shadow = document.getElementById('host').attachShadow({mode:'open'});
            shadow.appendChild(make('shadow-script', "window.scriptOrder.push(document.currentScript === null ? 'shadow' : 'leaked');"));
            const valid = removedBeforePreparation && window.scriptOrder.join(',') ===
                'connected,later,filled,parser-filled,clone,shadow';
            if (valid) document.getElementById('result').style.background = 'green';
            else console.error('Script preparation failed', removedBeforePreparation, window.scriptOrder.join(','));
        </script>`);
    assert.deepEqual(rgb(image, 10, 10), [0, 128, 0], log.split('\n')
        .filter(line => /Script preparation failed|exception/.test(line)).join('\n'));
});
