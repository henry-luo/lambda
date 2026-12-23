const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures, serveFixtureResources} = require('./render_fixture.cjs');

const xml = '<tree_data><node title="The guide"/></tree_data>';
const replies = {
    xml: ['Application/vnd.test+xml; charset=utf-8', xml],
    override: ['text/plain', xml],
    malformed: ['application/xml', '<tree_data><node></tree_data>'],
    html: ['text/html', '<title>Inert response</title><script>globalThis.ran = true</script>'],
};
const origin = serveFixtureResources((request, response) => {
    const reply = replies[request.url.slice(1)];
    if (!reply) return response.writeHead(404).end();
    response.writeHead(200, {'Content-Type': reply[0]}).end(reply[1]);
});
const render = renderFixtures('xhr-response-xml');
const cases = [
    {name: 'same document during completion and subsequent reads', path: 'xml', type: '', tag: 'tree_data'},
    {name: 'override before opening', path: 'override', type: '', override: 'text/xml', tag: 'tree_data'},
    {name: 'responseType=document shares the XML response', path: 'xml', type: 'document', tag: 'tree_data'},
    {name: 'malformed XML returns null', path: 'malformed', type: '', tag: null},
    {name: 'plain text returns null', path: 'override', type: '', tag: null},
    {name: 'HTML requires document mode', path: 'html', type: '', tag: null},
    {name: 'HTML document response keeps scripts inert', path: 'html', type: 'document', tag: 'HTML'},
    {name: 'explicit text mode disallows responseXML', path: 'xml', type: 'text', tag: 'InvalidStateError'},
];

for (const [index, fixture] of cases.entries()) {
    test(fixture.name, async () => {
        const {log} = await render('response-' + index, `<!doctype html><script>
          const type = ${JSON.stringify(fixture.type)};
          const url = ${JSON.stringify(origin() + '/' + fixture.path)};
          const request = new XMLHttpRequest();
          function read() {
            try { return request.responseXML; } catch (error) { return error.name; }
          }
          if (${Boolean(fixture.override)}) request.overrideMimeType(${JSON.stringify(fixture.override)});
          request.open('GET', url);
          request.responseType = type;
          const before = read();
          let atDone;
          request.onreadystatechange = () => { if (request.readyState === 4) atDone = read(); };
          request.onload = () => {
            const value = read();
            if (typeof gc === 'function') gc();
            const result = {
              before, tag: value?.documentElement?.tagName ?? value,
              title: value?.getElementsByTagName?.('node')[0]?.getAttribute('title') ?? null,
              cached: value === atDone && value === read() && (type !== 'document' || value === request.response),
              inert: !window.ran && (!value || !value.defaultView),
            };
            request.open('GET', url);
            result.reopened = read();
            console.log('XHR_XML_RESULT', JSON.stringify(result));
          };
          request.send();
        </script>`);
        const pending = fixture.type === 'text' ? 'InvalidStateError' : null;
        assert.deepEqual(loggedResult(log, 'XHR_XML_RESULT'), {
            before: pending, tag: fixture.tag, title: fixture.tag === 'tree_data' ? 'The guide' : null,
            cached: true, inert: true, reopened: pending,
        });
    });
}
