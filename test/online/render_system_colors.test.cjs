const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('system-colors');

test('system colors use the same light and dark palette in paint and CSSOM', async () => {
    const {image, log} = await render('control-palette', `<!doctype html><style>
      body { margin: 0 }
      .pane { display: inline-block; width: 80px; height: 80px; background: Canvas }
      .dark { color-scheme: dark }
      .button { width: 30px; height: 30px; background: ButtonFace;
        border: 4px solid; border-color: ButtonBorder; color: ButtonText }
      .disabled { color: GrayText }
    </style><div class="pane"><div class="button"></div><span class="disabled">Disabled</span></div><div
      class="pane dark"><div class="button"></div><span class="disabled">Disabled</span></div>
    <script>
      const read = pane => {
        const button = getComputedStyle(pane.querySelector('.button'));
        return {face: button.backgroundColor, border: button.borderTopColor, text: button.color,
          disabled: getComputedStyle(pane.querySelector('.disabled')).color};
      };
      console.log('SYSTEM_COLORS', JSON.stringify({light: read(document.querySelector('.pane')),
        dark: read(document.querySelector('.dark'))}));
    </script>`);
    assert.deepEqual(rgb(image, 50, 12), [255, 255, 255]);
    assert.deepEqual(rgb(image, 5, 12), [224, 224, 224]);
    assert.deepEqual(rgb(image, 2, 12), [118, 118, 118]);
    assert.deepEqual(rgb(image, 130, 12), [18, 18, 18]);
    assert.deepEqual(rgb(image, 85, 12), [59, 59, 59]);
    assert.deepEqual(loggedResult(log, 'SYSTEM_COLORS'), {
        light: {face: 'rgb(224, 224, 224)', border: 'rgb(118, 118, 118)', text: 'rgb(0, 0, 0)', disabled: 'rgb(117, 117, 117)'},
        dark: {face: 'rgb(59, 59, 59)', border: 'rgb(160, 160, 160)', text: 'rgb(255, 255, 255)', disabled: 'rgb(160, 160, 160)'},
    });
});
