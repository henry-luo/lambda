// D8.4.4, D8.4.6: the canonical module keeps its abrupt completion.
let firstError;
for (let i = 0; i < 2; i++) {
    try {
        const partial = require('./interp_cjs/failing.cjs');
        console.log('unexpected exports', partial.ready);
    } catch (error) {
        if (!i) firstError = error;
        console.log(error.message, error === firstError);
    }
}
console.log(globalThis.cjsAttempts, globalThis.cjsCycle);
