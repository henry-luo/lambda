const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const puppeteer = require('puppeteer');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const source = `<!doctype html><style>
    body { margin: 0; background: white }
    #stage { position: relative; top: 128px; width: 300px; height: 300px }
    #line { position: absolute; top: 48px; width: 300px; margin: 0;
        color: black; font: 56px/0 serif; text-align: center }
</style><svg width="0" height="0" style="position:absolute" xmlns="http://www.w3.org/2000/svg">
    <filter id="ink" filterUnits="userSpaceOnUse"><feOffset dx="0" dy="0"/></filter>
</svg><div id="stage"><p id="line">Receipt</p></div><script>
    const stage = document.getElementById('stage');
    const line = document.getElementById('line');
    const range = document.createRange();
    range.selectNodeContents(line);
    const baseline = range.getBoundingClientRect();
    const caret = range.cloneRange();
    caret.setStart(line.firstChild, 3);
    caret.collapse(true);
    const caretBaseline = caret.getBoundingClientRect();
    stage.style.transform = 'translate(7px, 19px)';
    line.style.transform = 'translate(13px, 81px)';
    const rect = line.getBoundingClientRect();
    const ink = range.getBoundingClientRect();
    const fragment = range.getClientRects()[0];
    const caretRect = caret.getBoundingClientRect();
    const delta = (a, b) => Math.round(a - b);
    window.rangeGeometry = {
        x: delta(ink.x, baseline.x), y: delta(ink.y, baseline.y),
        caretX: delta(caretRect.x, caretBaseline.x), caretY: delta(caretRect.y, caretBaseline.y),
        bound: fragment.x === ink.x && fragment.y === ink.y &&
            fragment.width === ink.width && fragment.height === ink.height,
        positive: ink.width > 0 && ink.height > 0,
    };
    const filter = document.getElementById('ink');
    filter.setAttribute('x', ink.left - rect.left - 8);
    filter.setAttribute('y', ink.top - rect.top - 8);
    filter.setAttribute('width', ink.width + 16);
    filter.setAttribute('height', ink.height + 16);
    line.style.filter = 'url(#ink)';
    console.log('Projected range ' + JSON.stringify(window.rangeGeometry));
</script>`;

const expected = {x: 20, y: 100, caretX: 20, caretY: 100, bound: true, positive: true};
const render = renderFixtures('range-client-geometry');

test('Range geometry follows both text transforms and enclosing transforms', async () => {
    const {log, image} = await render('client-projection', source);
    assert.deepEqual(loggedResult(log, 'Projected range'), expected);
    let ink = 0;
    for (let y = 228; y < 320; y++) {
        for (let x = 60; x < 275; x++) {
            if (image.data[(y * image.width + x) * 4] < 128) ink++;
        }
    }
    assert.ok(ink > 500, 'the text stays visible inside the filter region built from its Range');
});

test('Chromium agrees on the Range transform deltas', async () => {
    const scratch = fs.mkdtempSync(path.resolve(__dirname, '../../temp/browser-range-geometry-'));
    let browser;
    try {
        browser = await puppeteer.launch({headless: 'shell', executablePath: process.env.CHROME_HEADLESS_SHELL,
            userDataDir: path.join(scratch, 'profile')});
        const page = await browser.newPage();
        await page.setContent(source);
        assert.deepEqual(await page.evaluate(() => window.rangeGeometry), expected);
    } finally {
        if (browser) await browser.close();
        fs.rmSync(scratch, {recursive: true, force: true});
    }
});
