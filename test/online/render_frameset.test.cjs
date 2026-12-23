const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const puppeteer = require('puppeteer');
const {captureBrowser, parseOptions} = require('./capture_snapshots.cjs');
const {pngLibrary} = require('./compare_snapshots.cjs');
const {renderFixtures, rgb, serveFixtureResources} = require('./render_fixture.cjs');

const colors = {
    red: [255, 0, 0], green: [0, 255, 0], blue: [0, 0, 255],
    yellow: [255, 255, 0], magenta: [255, 0, 255],
};
const paneWidths = {red: 300, green: 300, blue: 600, yellow: 300, magenta: 900};
const frameset = `<!doctype html><title>Frame tracks</title>
    <frameset rows="80,*" cols="25%,*" frameborder="0">
        <frame src="red" scrolling="no">
        <frameset cols="1*,2*">
            <frame src="green" scrolling="no"><frame src="blue" scrolling="no">
        </frameset>
        <frame src="yellow" scrolling="no"><frame src="magenta" scrolling="no">
    </frameset>`;
const nestedDepth = 6;
let recursiveRequests = 0;
const origin = serveFixtureResources((request, response) => {
    const nested = /^\/nested\/(\d+)$/.exec(request.url);
    if (nested) {
        const depth = Number(nested[1]);
        const next = `/nested/${depth + 1}`;
        const source = depth === nestedDepth
            ? '<style>html { background: lime }</style>'
            : depth % 2
                ? `<style>body { margin: 0 } iframe { width: 100vw; height: 100vh; border: 0 }</style><iframe src="${next}"></iframe>`
                : `<frameset frameborder="0"><frame src="${next}" scrolling="no"></frameset>`;
        return response.writeHead(200, {'Content-Type': 'text/html'}).end('<!doctype html>' + source);
    }
    if (request.url === '/recursive') {
        recursiveRequests++;
        return response.writeHead(200, {'Content-Type': 'text/html'})
            .end('<!doctype html><frameset frameborder="0"><frame src="/recursive#same"></frameset>');
    }
    if (request.url === '/image-ready') {
        return response.writeHead(200, {'Content-Type': 'text/plain'}).end('ready');
    }
    if (request.url === '/green-icon.svg') {
        return response.writeHead(200, {'Content-Type': 'image/svg+xml'}).end(
            '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">' +
            '<rect width="16" height="16" fill="lime"/></svg>');
    }
    if (request.url === '/image-document') {
        return response.writeHead(200, {'Content-Type': 'text/html'}).end(`<!doctype html>
          <style>body { margin: 0 } img { display: block }</style><script>
          const request = new XMLHttpRequest();
          request.open('GET', '/image-ready');
          request.onload = () => {
            const icon = new Image();
            icon.onload = () => {
              if (icon.complete && icon.naturalWidth === 16) document.body.appendChild(icon);
            };
            icon.src = 'green-icon.svg';
          };
          request.send();
        </script>`);
    }
    if (request.url === '/image-frame') {
        return response.writeHead(200, {'Content-Type': 'text/html'})
            .end('<!doctype html><frameset frameborder="0"><frame src="/image-document"></frameset>');
    }
    const name = request.url.slice(1);
    const color = colors[name];
    const embedded = name === 'green';
    const selector = embedded ? 'html.embedded, html.embedded div' : 'html, div';
    response.writeHead(200, {'Content-Type': 'text/html'});
    response.end(color ? `<!doctype html><style>
        @media (width: ${paneWidths[name]}px) { ${selector} { background: rgb(${color.join(',')}); } }
        body { margin: 0; }
        div { width: 1200px; height: 800px; }
    </style>${embedded ? `<script>
        if (self !== top && top.document.title === 'Frame tracks') {
            document.documentElement.className = 'embedded';
        }
    </script>` : ''}<div></div>` : frameset);
});

function checkPanes(image) {
    // Adjacent samples check that the oversized child documents stay clipped to their panes.
    for (const [x, y, name] of [[299, 79, 'red'], [300, 79, 'green'],
        [599, 79, 'green'], [600, 79, 'blue'], [299, 80, 'yellow'], [300, 80, 'magenta'],
        [1199, 799, 'magenta']]) {
        assert.deepEqual(rgb(image, x, y), colors[name], `${name} pane at (${x}, ${y})`);
    }
}

const render = renderFixtures('legacy-frameset');
test('Radiant tiles separately loaded frame documents into nested framesets', async () => {
    const {image} = await render('pane-grid', {url: origin()});
    checkPanes(image);
});

test('distinct documents can nest through both frame and iframe', async () => {
    const {image} = await render('nested-documents', {url: origin() + '/nested/0'});
    assert.deepEqual(rgb(image, 80, 80), colors.green);
});

test('a fragment does not make a recursive frame URL a new document', async () => {
    await render('recursive', {url: origin() + '/recursive'});
    assert.equal(recursiveRequests, 1);
});

test('a child can load a detached image that is already in the shared disk cache', async () => {
    const {image: first} = await render('top-script-image', {url: origin() + '/image-document'});
    assert.deepEqual(rgb(first, 8, 8), colors.green);
    const {image} = await render('frame-script-image', {url: origin() + '/image-frame'});
    assert.deepEqual(rgb(image, 8, 8), colors.green);
});

test('Chromium tiles the same separately loaded frame documents', async () => {
    const root = path.resolve(__dirname, '../..');
    const scratch = fs.mkdtempSync(path.join(root, 'temp/browser-frameset-'));
    let browser;
    try {
        browser = await puppeteer.launch({headless: 'shell', executablePath: process.env.CHROME_HEADLESS_SHELL,
            userDataDir: path.join(scratch, 'profile')});
        const imagePath = path.join(scratch, 'browser.png');
        const result = await captureBrowser(browser, {url: origin()}, imagePath, parseOptions([], root));
        assert.equal(result.ok, true, result.error);
        checkPanes(pngLibrary(root).sync.read(fs.readFileSync(imagePath)));
    } finally {
        if (browser) await browser.close();
        fs.rmSync(scratch, {recursive: true, force: true});
    }
});
