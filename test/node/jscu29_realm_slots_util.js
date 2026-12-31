const sameValue = require('./_same_value');
const util = require('util');

const first = util;
gc();
sameValue(require('util'), first);
sameValue(util.format('%s:%d', 'slot', 29), 'slot:29');
sameValue(typeof util.inspect, 'function');

const buffer = require('buffer');
const buffer_first = buffer;
const BufferConstructor = buffer.Buffer;
const BufferPrototype = BufferConstructor.prototype;
gc();
sameValue(require('buffer'), buffer_first);
sameValue(buffer.Buffer, BufferConstructor);
sameValue(BufferConstructor.prototype, BufferPrototype);
sameValue(BufferConstructor.from('slots').toString(), 'slots');

const readline = require('readline');
const readline_first = readline;
const readline_promises = require('readline/promises');
gc();
sameValue(require('readline'), readline_first);
sameValue(require('readline/promises'), readline_promises);
sameValue(typeof readline.createInterface, 'function');

const fs = require('fs');
const fs_first = fs;
const fs_promises = fs.promises;
gc();
sameValue(require('fs'), fs_first);
sameValue(fs.promises, fs_promises);
sameValue(typeof fs.statSync, 'function');

console.log('realm slots util ok');
