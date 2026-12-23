const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, loggedResult, serveFixtureResources} = require('./render_fixture.cjs');

const page = `<!doctype html><iframe id="child"></iframe><script>
    const origin = location.origin;
    const events = [];
    const errors = [];
    window.addEventListener('message', event => {
        events.push([event.data.id, event.origin === origin, event.source === window]);
    });
    function reportError(operation) {
        try { operation(); } catch (error) { errors.push(error.name); }
    }

    const payload = {id: 'copied'};
    postMessage(payload, origin + '/same-origin');
    payload.id = 'mutated';
    window.postMessage({id: 'options'}, {targetOrigin: origin});
    window.postMessage({id: 'default'});
    window.postMessage({id: 'any'}, '*');
    window.postMessage({id: 'foreign-origin'}, 'https://example.invalid');
    window.postMessage({id: 'foreign-options'}, {targetOrigin: 'https://example.invalid'});
    window.postMessage({id: 'opaque'}, 'data:text/plain,opaque');
    reportError(() => window.postMessage({id: 'invalid'}, '/relative'));
    reportError(() => window.postMessage.call(document, {id: 'wrong-receiver'}, '*'));
    // Until a child realm is reachable through WindowProxy, calling through
    // the provisional wrapper may fail. It must never notify the parent.
    try { document.getElementById('child').contentWindow.postMessage({id: 'child-only'}, '*'); } catch {}

    setTimeout(() => console.log('WINDOW_MESSAGE', JSON.stringify({events, errors})), 10);
</script>`;

const origin = serveFixtureResources((request, response) => {
    response.writeHead(200, {'Content-Type': 'text/html'}).end(page);
});
const render = renderFixtures('window-message');

test('Window messages retain the sender and are delivered only to the addressed Window and origin', async () => {
    const {log} = await render('origin-and-window', {url: origin()},
        {...process.env, LAMBDA_POST_LOAD_SETTLE_MS: '200'});
    const result = loggedResult(log, 'WINDOW_MESSAGE');
    assert.deepEqual(result.errors, ['SyntaxError', 'TypeError']);
    assert.deepEqual(result.events, [
        ['copied', true, true],
        ['options', true, true],
        ['default', true, true],
        ['any', true, true],
    ]);
});
