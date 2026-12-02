const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('custom-element-upgrade');
const source = `<!doctype html><script>
  const make = (id, doc = document) => {
    const part = doc.createElement('upgrade-part');
    part.id = id;
    return part;
  };
  const detached = document.createDocumentFragment();
  const outer = make('root'), light = make('light');
  const dark = make('shadow'), after = make('after');
  outer.attachShadow({mode:'closed'}).append(dark);
  outer.append(light, after);
  detached.append(outer);
  const foreign = document.implementation.createHTMLDocument('foreign');
  const foreignChild = make('foreign', foreign);
  foreign.body.append(foreignChild);
  const template = document.createElement('template');
  template.innerHTML = '<upgrade-part id="template"></upgrade-part>';
  const copied = template.content.cloneNode(true);
  const cloned = copied.firstElementChild;
  const original = template.content.firstElementChild;
  original.remove();
  const order = [];
  class Part extends HTMLElement {
    #value = 7;
    constructor() {
      super();
      order.push(this.id);
      if (this === outer) after.remove();
    }
    get value() { return this.#value; }
    connectedCallback() { order.push('connected:' + this.id); }
  }
  customElements.define('upgrade-part', Part);
  const upgrade = CustomElementRegistry.prototype.upgrade;
  const result = {method:typeof upgrade, before:order.slice()};
  if (typeof upgrade === 'function') {
    const errorName = callback => {
      try { callback(); } catch (error) { return error.name; }
      return null;
    };
    result.arity = upgrade.length;
    result.errors = [errorName(() => upgrade.call({}, detached)),
      errorName(() => customElements.upgrade()), errorName(() => customElements.upgrade({}))];
    customElements.upgrade(foreign);
    customElements.upgrade(original);
    customElements.upgrade(copied);
    result.inert = [foreignChild, original, cloned].map(node => node instanceof Part);
    const holder = document.createElement('div');
    holder.append(copied);
    customElements.upgrade(holder);
    result.result = typeof upgrade.call(customElements, detached);
    customElements.upgrade(detached);
    result.upgraded = [cloned, outer, dark, light, after].map(node => [node instanceof Part, node.value]);
  }
  console.log('CUSTOM_ELEMENT_UPGRADE', JSON.stringify({...result, order}));
</script>`;

test('the global registry upgrades detached shadow-inclusive candidates in tree order', async () => {
    const {log} = await render('upgrade-detached', source);
    assert.deepEqual(loggedResult(log, 'CUSTOM_ELEMENT_UPGRADE'), {
        method:'function', arity:1, before:[],
        errors:['TypeError', 'TypeError', 'TypeError'], inert:[false, false, false], result:'undefined',
        upgraded:Array.from({length:5}, () => [true, 7]),
        order:['template', 'root', 'shadow', 'light', 'after'],
    });
});
