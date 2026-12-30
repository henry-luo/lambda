'use strict';

const checkError = (error, validator) => {
    if (error.name !== validator.name) throw error;
};

function expectsError(validator) {
    const assertion = checkError;
    return function(error) {
        assertion(error, validator);
        return true;
    };
}

if (typeof module !== 'undefined') {
    module.exports = { expectsError };
}

console.log('cjs helper loaded');
