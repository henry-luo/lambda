const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, loggedResult, serveFixtureResources, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('xhr-response-headers');
const origin = serveFixtureResources((request, response) => {
    const path = new URL(request.url, 'http://fixture.test');
    if (path.pathname === '/page') {
        response.writeHead(200, {'Content-Type': 'text/html'}).end(pageHtml(path.searchParams.get('sync') === '1'));
    } else if (path.pathname === '/redirect') {
        response.writeHead(302, {Location: '/payload', 'X-Redirect-Only': 'old'}).end();
    } else if (path.pathname === '/payload') {
        response.writeHead(200, ['X-Multi', 'first', 'X-Multi', 'second', 'X-Empty', '', 'Xabc', 'a', 'X_abc', 'b',
            'Set-Cookie', 'xhr-fixture=present; SameSite=Lax', 'Content-Type', 'application/json']);
        response.end('{"ready":true}');
    } else {
        response.writeHead(404).end();
    }
});

function pageHtml(sync) {
    return String.raw`<!doctype html><style>body{margin:0}#ready{width:80px;height:80px;background:red}</style>
    <div id="ready"></div><script>
    var xhr=new XMLHttpRequest();
    function noHeaders(){return xhr.getAllResponseHeaders()===''&&xhr.getResponseHeader('x-multi')===null}
    var blank=noHeaders();
    xhr.open('GET','/redirect',${!sync});
    blank=blank&&noHeaders();
    xhr.onload=function(){try{
        if(typeof gc==='function')gc();
        var rows=xhr.getAllResponseHeaders().split('\r\n').filter(Boolean), parsed={}, names=[];
        rows.forEach(function(row){
            var colon=row.indexOf(':'), name=colon<0?row:row.slice(0,colon);
            if(!/^[a-z0-9_-]+$/.test(name))throw new TypeError('Invalid response header name');
            names.push(name.toUpperCase());
            parsed[name]=row.slice(colon+1).trim();
        });
        var result={blank:blank,
            sorted:names.join(',')===names.slice().sort().join(','),
            combined:xhr.getResponseHeader('X-MuLtI'), serialized:parsed['x-multi'],
            empty:xhr.getResponseHeader('x-empty'),
            hidden:xhr.getResponseHeader('set-cookie')===null&&parsed['set-cookie']===undefined,
            finalOnly:xhr.getResponseHeader('x-redirect-only')===null&&parsed['x-redirect-only']===undefined,
            ready:JSON.parse(xhr.responseText).ready};
        xhr.open('GET','/payload',${!sync});
        result.reopened=noHeaders();
        window.probeResult=result;
        document.getElementById('ready').style.background='lime';
        console.log('XHR_HEADERS_RESULT',JSON.stringify(result));
    }catch(error){window.probeResult={error:String(error)};console.log('XHR_HEADERS_RESULT',JSON.stringify(window.probeResult))}};
    xhr.send();
    </script>`;
}

const expected = {blank: true, sorted: true, combined: 'first, second', serialized: 'first, second',
    empty: '', hidden: true, finalOnly: true, ready: true, reopened: true};

for (const sync of [false, true]) {
    test(`XHR publishes final response fields in ${sync ? 'sync' : 'async'} mode`, async () => {
        const name = sync ? 'sync' : 'async';
        const {image, log} = await render(name, {url: `${origin()}/page?sync=${Number(sync)}`});
        assert.deepEqual(loggedResult(log, 'XHR_HEADERS_RESULT'), expected);
        assert.deepEqual(rgb(image, 40, 40), [0, 255, 0]);
    });
}
