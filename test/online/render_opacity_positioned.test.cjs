const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, rgb} = require('./render_fixture.cjs');
const {fixtures, fixtureHtml} = require('./opacity_positioned_fixtures.cjs');
const render = renderFixtures('opacity-positioned');
for (const [index, fixture] of fixtures.entries()) {
    test(fixture.name, async () => {
        const {image} = await render('opacity-positioned-' + index, fixtureHtml(fixture));
        const pixel = rgb(image, 30, fixture.sampleY || 30);
        for (let channel = 0; channel < 3; channel++)
            assert.ok(Math.abs(pixel[channel] - fixture.expected[channel]) <= 1,
                'group/clip pixel ' + pixel + ' expected ' + fixture.expected);
        assert.deepEqual(rgb(image, 5, 5), [255,255,255], 'uncovered backdrop stays white');
    });
}

test('inline opacity applies to generated text and color glyphs', async () => {
    const {image} = await render('inline-generated-opacity', `<!doctype html><style>
        body { margin: 0; background: white; color: black; font: 36px sans-serif }
        .box { display: inline-block; vertical-align: top; width: 80px; height: 80px }
        .pseudo::after { content: "✅"; position: relative; opacity: 0 }
        #word::after { content: "A" }
        #visible::after { opacity: 1 }
        #partial::after { opacity: .35 }
        </style><div class="box pseudo" id="emoji"></div><div class="box pseudo" id="word"></div><div class="box"><span style="opacity:0">✅</span></div><div class="box pseudo" id="visible"></div><div class="box pseudo" id="partial"></div>`);
    const ink = Array.from({length:5}, (_, box) => {
        let count = 0, darkest = 255;
        for (let y = 0; y < 80; y++) for (let x = box * 80; x < (box + 1) * 80; x++) {
            const lowest = Math.min(...rgb(image, x, y));
            if (lowest < 254) count++;
            darkest = Math.min(darkest, lowest);
        }
        return {count, darkest};
    });
    assert.deepEqual(ink.slice(0, 3).map(box => box.count), [0, 0, 0]);
    assert.ok(ink[3].count > 100 && ink[3].darkest < 100);
    assert.ok(ink[4].count > 100 && ink[4].darkest >= 164 && ink[4].darkest < 240);
});

test('inline opacity composites positioned descendants together', async () => {
    const {image} = await render('inline-overlapping-opacity', `<!doctype html><style>
        body { margin: 0; background: white }
        .scope { opacity: .5 }
        .layer { position: absolute; top: 10px; width: 40px; height: 30px }
        .lower { left: 10px; background: red; z-index: -1 }
        .middle { left: 20px; background: green }
        .upper { left: 30px; background: blue; z-index: 1 }
        </style><span class="scope"><span class="lower layer"></span><span class="middle layer"></span><span class="upper layer"></span></span>`);
    for (const [x, expected] of [[15, [255, 127, 127]], [25, [127, 191, 127]], [35, [127, 127, 255]]]) {
        const pixel = rgb(image, x, 20);
        assert.ok(pixel.every((channel, i) => Math.abs(channel - expected[i]) <= 1),
            `pixel at ${x} ${pixel} expected ${expected}`);
    }
});
