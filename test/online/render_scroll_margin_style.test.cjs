const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {test} = require('node:test');
const puppeteer = require('puppeteer');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');

const source = `<!doctype html>
<style>
    body { margin: 0; --header: 128px }
    header { height: var(--header) }
    #anchor { position: relative; height: 40px; width: 40px; background: red; scroll-margin-top: var(--header) }
    #spacing { font-size: 20px; direction: rtl; --spacing: 1em 2em -3px 4px;
        scroll-margin: var(--spacing); scroll-margin-inline: calc(-1em + 2px) 1em }
    #spacing::before { content: ''; scroll-margin-block: 9px 12px }
    #owner { scroll-margin-right: 14px }
    #inherits { scroll-margin-right: inherit }
    #invalid { --bad: 50%; scroll-margin-top: var(--bad) }
</style>
<header></header><div id="anchor"></div><div id="spacing"></div>
<div id="owner"><div id="inherits"></div></div><div id="invalid"></div>
<script>
    const anchor = document.getElementById('anchor');
    const style = getComputedStyle(anchor);
    let offset = 0;
    for (let parent = anchor; parent; parent = parent.offsetParent) offset += parent.offsetTop;
    const lock = offset - (parseFloat(style.scrollMarginTop) || 0);
    if (lock === 0) anchor.style.background = 'lime';
    const initial = style.getPropertyValue('scroll-margin-top');
    document.body.style.setProperty('--header', '96px');
    const spacing = document.getElementById('spacing');
    const current = getComputedStyle(spacing);
    const pseudo = getComputedStyle(spacing, '::before');
    window.scrollMargin = {
        offset, lock, initial, updated: style.scrollMarginTop, defaultLeft: style.scrollMarginLeft,
        top: current.scrollMarginTop, right: current.scrollMarginRight,
        bottom: current.scrollMarginBottom, left: current.scrollMarginLeft,
        blockStart: current.scrollMarginBlockStart, inlineStart: current.scrollMarginInlineStart,
        pseudo: pseudo.scrollMarginTop, inherited: getComputedStyle(document.getElementById('inherits')).scrollMarginRight,
        invalid: getComputedStyle(document.getElementById('invalid')).scrollMarginTop,
    };
    console.log('Computed scroll margins ' + JSON.stringify(window.scrollMargin));
</script>`;

const expected = {
    offset: 128, lock: 0, initial: '128px', updated: '96px', defaultLeft: '0px',
    top: '20px', right: '-18px', bottom: '-3px', left: '20px', blockStart: '20px', inlineStart: '-18px',
    pseudo: '9px', inherited: '14px', invalid: '0px',
};
const render = renderFixtures('scroll-margin-style');

test('CSSOM reads signed scroll margins and tracks live variables before layout', async () => {
    const {log, image} = await render('scroll-margin', source);
    assert.deepEqual(loggedResult(log, 'Computed scroll margins'), expected);
    assert.deepEqual(rgb(image, 10, 100), [0, 255, 0]);
});

test('Chromium agrees on the computed scroll margins', async () => {
    const scratch = fs.mkdtempSync(path.resolve(__dirname, '../../temp/browser-scroll-margin-'));
    let browser;
    try {
        browser = await puppeteer.launch({headless: 'shell', executablePath: process.env.CHROME_HEADLESS_SHELL,
            userDataDir: path.join(scratch, 'profile')});
        const page = await browser.newPage();
        await page.setContent(source);
        assert.deepEqual(await page.evaluate(() => window.scrollMargin), expected);
    } finally {
        if (browser) await browser.close();
        fs.rmSync(scratch, {recursive: true, force: true});
    }
});
