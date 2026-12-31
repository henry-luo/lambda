const sameValue = require('./_same_value');
const events = require('events');

const first = new events.EventEmitter();
let count = 0;
first.on('value', () => count++);
gc();
first.emit('value');

const second = require('events');
sameValue(second, events);
sameValue(count, 1);

const module_names = [
  'string_decoder', 'constants', 'tty', 'os', 'punycode', 'path',
  'perf_hooks', 'querystring', 'url', 'worker_threads', 'v8', 'timers',
  'timers/promises',
];
const namespaces = [];
for (const name of module_names) {
  const namespace_item = require(name);
  sameValue(require(name), namespace_item);
  namespaces.push(namespace_item);
}
gc();
for (let index = 0; index < module_names.length; index++) {
  sameValue(require(module_names[index]), namespaces[index]);
}

process.setUncaughtExceptionCaptureCallback(() => {});
gc();
sameValue(process.hasUncaughtExceptionCaptureCallback(), true);
process.setUncaughtExceptionCaptureCallback(null);
sameValue(process.hasUncaughtExceptionCaptureCallback(), false);
console.log('jube persistent value slots ok');
