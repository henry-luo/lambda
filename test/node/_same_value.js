// Check slot identity without depending on Node's assert module.
module.exports = function sameValue(actual, expected) {
  if (!Object.is(actual, expected)) throw new Error('unexpected slot value');
};
