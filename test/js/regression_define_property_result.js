// @document dom_module_props.html
// A host-created object uses the ordinary descriptor bridge even in MIR.
const target = Object.create(Object.prototype);
const key = Symbol("key");
const define = Object.defineProperty;
console.log(define(target, "n", {value: 42, configurable: true}) === target);
console.log(define(target, key, {get: () => target.n}) === target, target[key]);
console.log(Reflect.defineProperty(target, "n", {value: 43}) === true, target[key]);
console.log(Reflect.defineProperty(target, key, {value: 0}) === false, target[key]);
