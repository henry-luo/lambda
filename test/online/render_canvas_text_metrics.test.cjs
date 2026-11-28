const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const puppeteer = require('puppeteer');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');

const source = `<!doctype html>
<style>
    body { margin: 0 }
    #title { width: 40px; height: var(--title-ink, 0px); background: lime }
</style>
<div id="title"></div>
<script>
    function measure(ctx) {
        ctx.font = '32px serif';
        const cap = ctx.measureText('H');
        const lower = ctx.measureText('g');
        const blank = ctx.measureText('  ');
        const empty = ctx.measureText('');
        const mark = ctx.measureText("'");
        const originalAscent = cap.actualBoundingBoxAscent;
        ctx.font = '64px serif';
        const large = ctx.measureText('H');
        return {
            ink: cap.actualBoundingBoxAscent > 0 && cap.actualBoundingBoxDescent <= 1 &&
                 lower.actualBoundingBoxDescent > cap.actualBoundingBoxDescent,
            signed: mark.actualBoundingBoxDescent < 0,
            blank: blank.width > 0 && empty.width === 0 &&
                   blank.actualBoundingBoxAscent === 0 && blank.actualBoundingBoxDescent === 0 &&
                   empty.actualBoundingBoxAscent === 0 && empty.actualBoundingBoxDescent === 0,
            face: cap.fontBoundingBoxAscent > originalAscent && cap.fontBoundingBoxDescent > 0 &&
                  cap.fontBoundingBoxAscent === empty.fontBoundingBoxAscent &&
                  cap.fontBoundingBoxDescent === lower.fontBoundingBoxDescent,
            scales: large.width > cap.width && large.actualBoundingBoxAscent > originalAscent &&
                    large.fontBoundingBoxAscent > cap.fontBoundingBoxAscent &&
                    cap.actualBoundingBoxAscent === originalAscent,
            height: Math.round(cap.actualBoundingBoxAscent + lower.actualBoundingBoxDescent),
        };
    }
    window.metrics = {
        dom: measure(document.createElement('canvas').getContext('2d')),
        offscreen: measure(new OffscreenCanvas(40, 40).getContext('2d')),
    };
    document.getElementById('title').style.setProperty('--title-ink', window.metrics.dom.height + 'px');
    console.log('Canvas vertical metrics ' + JSON.stringify(window.metrics));
</script>`;

function assertMetrics(metrics) {
    for (const [context, {height, ...checks}] of Object.entries(metrics)) {
        assert.deepEqual(checks, {ink: true, signed: true, blank: true, face: true, scales: true}, context);
        assert.ok(height > 10 && height < 40, context + ' measured title height');
    }
    assert.deepEqual(metrics.dom, metrics.offscreen);
}

const render = renderFixtures('canvas-text-metrics');

test('Canvas exposes glyph and font bounds for sizing a DOM title', async () => {
    const {log, image} = await render('title-ink', source);
    assertMetrics(loggedResult(log, 'Canvas vertical metrics'));
    assert.deepEqual(rgb(image, 10, 10), [0, 255, 0]);
    assert.notDeepEqual(rgb(image, 10, 45), [0, 255, 0]);
});

test('Chromium agrees on Canvas glyph and font bound relationships', async () => {
    const scratch = fs.mkdtempSync(path.resolve(__dirname, '../../temp/browser-canvas-text-metrics-'));
    let browser;
    try {
        browser = await puppeteer.launch({headless: 'shell', executablePath: process.env.CHROME_HEADLESS_SHELL,
            userDataDir: path.join(scratch, 'profile')});
        const page = await browser.newPage();
        await page.setContent(source);
        assertMetrics(await page.evaluate(() => window.metrics));
    } finally {
        if (browser) await browser.close();
        fs.rmSync(scratch, {recursive: true, force: true});
    }
});
