globalThis.cjsAttempts = (globalThis.cjsAttempts || 0) + 1;
exports.ready = false;
// Only a live cycle may observe the unfinished exports object.
globalThis.cjsCycle = require('./failing.cjs').ready;
throw new Error('module failure');
