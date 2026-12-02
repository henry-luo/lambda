const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('attribute-presence-ns');
const source = `<!doctype html><div id="plain" data-ready></div>
  <svg><use id="use" xlink:href="#shape"></use></svg><script>
  const html = document.getElementById('plain');
  const use = document.getElementById('use');
  const xlink = 'http://www.w3.org/1999/xlink';
  const has = Element.prototype.hasAttributeNS;
  const result = {method:typeof has};
  if (typeof has === 'function') {
    html.setAttribute('undefined', '');
    use.setAttributeNS('urn:first', 'p:flag', '');
    use.setAttributeNS('urn:second', 'p:flag', '');
    const detects = () => ['urn:first','urn:second'].map(ns => use.hasAttributeNS(ns, 'flag'));
    const errorName = callback => {
      try { callback(); } catch (error) { return error.name; }
      return null;
    };
    result.arity = has.length;
    result.plain = [html.hasAttributeNS(null, 'data-ready'), html.hasAttributeNS('', 'data-ready'),
      html.hasAttributeNS(undefined, 'data-ready'), html.hasAttributeNS(null, 'DATA-READY'),
      html.hasAttributeNS(null, undefined), html.hasAttributeNS(null, 'data-ready\\0')];
    result.foreign = [use.hasAttributeNS(xlink, 'href'), use.hasAttributeNS(xlink, 'xlink:href'),
      use.hasAttributeNS(xlink, 'HREF'), use.hasAttributeNS(null, 'href'), use.hasAttributeNS('urn:other', 'href')];
    result.sameQualified = detects();
    use.removeAttributeNS('urn:first', 'flag');
    result.afterRemove = detects();
    const calls = [];
    result.coerced = use.hasAttributeNS({toString() { calls.push('ns'); return xlink; }},
      {toString() { calls.push('name'); return 'href'; }});
    result.calls = calls;
    result.errors = [errorName(() => has.call({}, null, 'data-ready')),
      errorName(() => html.hasAttributeNS(null)), errorName(() => use.hasAttributeNS(Symbol(), 'href'))];
  }
  console.log('ATTRIBUTE_PRESENCE_NS', JSON.stringify(result));
</script>`;

test('attribute presence uses the expanded name and the Element receiver', async () => {
    const {log} = await render('attribute-presence', source);
    assert.deepEqual(loggedResult(log, 'ATTRIBUTE_PRESENCE_NS'), {
        method:'function', arity:2,
        plain:[true, true, true, false, true, false],
        foreign:[true, false, false, false, false],
        sameQualified:[true, true], afterRemove:[false, true],
        coerced:true, calls:['ns', 'name'], errors:['TypeError', 'TypeError', 'TypeError'],
    });
});
