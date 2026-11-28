const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('element-part');
const source = `<!doctype html><div id="host"></div><svg><g id="shape" part="mark"></g></svg><script>
  const host = document.getElementById('host');
  const shadow = host.attachShadow({mode:'open'});
  shadow.innerHTML = '<div part="controls"></div>';
  const control = shadow.firstElementChild;
  const descriptor = Object.getOwnPropertyDescriptor(Element.prototype, 'part');
  const result = {getter:typeof descriptor?.get, setter:typeof descriptor?.set};
  if (descriptor) {
    const part = control.part;
    const other = document.getElementById('shape');
    result.stable = [part === descriptor.get.call(control), part !== other.part, part instanceof DOMTokenList];
    part.add('menu-item', 'Main', 'menu-item');
    result.added = [control.getAttribute('part'), part.length, part[1], part.contains('main')];
    control.setAttribute('part', 'replacement');
    part.toggle('icon');
    part.remove('replacement');
    result.changed = [part.item(0), String(part), [...part]];
    const ns = 'urn:separate';
    other.setAttributeNS(ns, 'part', 'other');
    other.part = 'new label';
    other.part.value = 'new mark';
    result.forwarded = [other.getAttributeNS(null, 'part'), other.getAttributeNS(ns, 'part'), other.part.value];
    try { descriptor.get.call({}); } catch (error) { result.error = error.name; }
  }
  console.log('ELEMENT_PART', JSON.stringify(result));
</script>`;

test('Element.part exposes a stable token list and forwards writes to its attribute', async () => {
    const {log} = await render('shadow-part', source);
    assert.deepEqual(loggedResult(log, 'ELEMENT_PART'), {
        getter:'function', setter:'function', stable:[true, true, true],
        added:['controls menu-item Main', 3, 'menu-item', false],
        changed:['icon', 'icon', ['icon']], forwarded:['new mark', 'other', 'new mark'],
        error:'TypeError',
    });
});
