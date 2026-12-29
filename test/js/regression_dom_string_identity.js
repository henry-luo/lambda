// @document dom_module_props.html
// A DOM string can reach the host String prototype from compiled code.
const span = document.createElement("span");
span.setAttribute("data-path", "/frame");
const path = span.getAttribute("data-path");
console.log(path.toString(), path.valueOf());
const wrapped = new String(path);
console.log(String.prototype.toString.call(wrapped), String.prototype.valueOf.call(wrapped));
