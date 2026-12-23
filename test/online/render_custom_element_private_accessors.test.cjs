const assert = require('node:assert/strict');
const {test} = require('node:test');
const {loggedResult, renderFixtures} = require('./render_fixture.cjs');

const render = renderFixtures('custom-element-private-accessors');
const source = `<!doctype html><private-control id="existing"></private-control><script>
  const mixin = Base => class extends Base {
    #state = 'initial';
    get #value() { return this.#state; }
    set #value(next) { this.#state = next; }
    get #readonly() { return this.#state; }
    set #writeonly(next) { this.#state = next; }
    read() { return this.#value; }
    write(state) { this.#value = state; }
    readWriteOnly() { return this.#writeonly; }
    writeReadOnly() { this.#readonly = 'changed'; }
    branded(owner) { return #value in owner; }
  };
  class Control extends mixin(HTMLElement) { constructor() { super(...arguments); } }
  const existing = document.getElementById('existing');
  const publicKeysBefore = Reflect.ownKeys(existing);
  const result = {};
  try {
    customElements.define('private-control', Control);
    const fresh = document.createElement('private-control');
    const manual = new Control();
    existing.write('existing');
    fresh.write('fresh');
    if (typeof gc === 'function') gc();
    const errorName = callback => {
      try { callback(); } catch (error) { return error.name; }
      return null;
    };
    result.states = [existing.read(), fresh.read(), manual.read()];
    result.brand = [existing.branded(existing), existing.branded(fresh), existing.branded({})];
    result.errors = [errorName(() => fresh.readWriteOnly()), errorName(() => fresh.writeReadOnly()),
      errorName(() => fresh.read.call({}))];
    // Legacy native members can already be visible. Installing private
    // fields and accessors must add no public own keys of either key type.
    const keysAfter = Reflect.ownKeys(existing);
    result.hidden = keysAfter.length === publicKeysBefore.length &&
      keysAfter.every((key, index) => key === publicKeysBefore[index]);
  } catch (error) { result.error = [error.name, error.message]; }
  console.log('NATIVE_PRIVATE_ACCESSOR', JSON.stringify(result));
</script>`;

test('private accessors use the native element instance slots in a class mixin', async () => {
    const {log} = await render('private-mixin', source);
    assert.deepEqual(loggedResult(log, 'NATIVE_PRIVATE_ACCESSOR'), {
        states:['existing', 'fresh', 'initial'], brand:[true, true, false],
        errors:['TypeError', 'TypeError', 'TypeError'], hidden:true,
    });
});
