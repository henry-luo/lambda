const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('custom-element-template');
const source = `<!doctype html><div id="host"></div><script>
  let constructed = 0;
  class TemplatePart extends HTMLElement {
    #configuration = 'initial';
    constructor() {
      super();
      constructed++;
      if (Object.hasOwn(this, 'configuration')) {
        const value = this.configuration;
        delete this.configuration;
        this.configuration = value;
      }
    }
    get configuration() { return this.#configuration; }
    set configuration(value) { this.#configuration = value; }
  }
  customElements.define('template-part', TemplatePart);
  const template = document.createElement('template');
  template.innerHTML = '<template-part></template-part>';
  const fragment = template.content.cloneNode(true);
  const part = fragment.firstElementChild;
  const inspect = node => {
    let field;
    try { field = typeof node.configuration; }
    catch (error) { field = error.name; }
    return [node instanceof TemplatePart, node instanceof HTMLElement, field];
  };
  const before = [inspect(template.content.firstElementChild), inspect(part), constructed];
  try { part.configuration = 'from template'; } catch (error) {}
  const ownValue = Object.hasOwn(part, 'configuration');
  const shadow = document.getElementById('host').attachShadow({mode:'open'});
  shadow.appendChild(fragment);
  const after = [shadow.firstElementChild === part, part instanceof TemplatePart,
    constructed, part.configuration, Object.hasOwn(part, 'configuration')];
  const direct = document.createElement('template-part');
  console.log('CUSTOM_ELEMENT_TEMPLATE', JSON.stringify({before, ownValue, after,
    direct:[direct instanceof TemplatePart, direct.configuration, constructed]}));
</script>`;

test('template parts expose the registered prototype when upgraded', async () => {
    const {log} = await render('upgrade-template-part', source);
    assert.deepEqual(loggedResult(log, 'CUSTOM_ELEMENT_TEMPLATE'), {
        before:[[false, true, 'undefined'], [false, true, 'undefined'], 0],
        ownValue:true,
        after:[true, true, 1, 'from template', false],
        direct:[true, 'initial', 2],
    });
});

test('a host keeps the identity of its shadow root across collection', async () => {
    const html = `<!doctype html><div id="connected"></div><div id="declared">
        <template shadowrootmode="open"><slot></slot></template></div><script>
        const cache = new WeakMap();
        const connected = document.getElementById('connected');
        const declared = document.getElementById('declared');
        const detached = document.createElement('div');
        const namesBefore = Reflect.ownKeys(connected);
        function renderPart(root) {
            if (cache.has(root)) return;
            cache.set(root, 'connected');
            root.append(document.createElement('span'));
        }
        function remember() {
            connected.attachShadow({mode: 'open'});
            detached.attachShadow({mode: 'open'});
            renderPart(connected.shadowRoot);
            cache.set(declared.shadowRoot, 'declared');
            cache.set(detached.shadowRoot, 'detached');
        }
        remember();
        for (let i = 0; i < 200; ++i) {
            const allocation = {value: ['temporary', i]};
            if (allocation.value[1] !== i) throw new Error('wrong allocation');
        }
        renderPart(connected.shadowRoot);
        const namesAfter = Reflect.ownKeys(connected);
        console.log('SHADOW_ROOT_IDENTITY', JSON.stringify({
            connected: cache.get(connected.shadowRoot) === 'connected',
            declared: cache.get(declared.shadowRoot) === 'declared',
            detached: cache.get(detached.shadowRoot) === 'detached',
            parts: connected.shadowRoot.children.length,
            publicKeys: namesBefore.length === namesAfter.length &&
                namesBefore.every((key, index) => key === namesAfter[index])
        }));
    </script>`;
    const {log} = await render('owned-shadow-root', html,
        {...process.env, LAMBDA_GC_FORCE_EVERY: '31'});
    assert.deepEqual(loggedResult(log, 'SHADOW_ROOT_IDENTITY'), {
        connected: true, declared: true, detached: true, parts: 1, publicKeys: true,
    });
});
