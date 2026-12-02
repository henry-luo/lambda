import radiant

// Both the Lambda controls and the interoperation fixture use the Radiant host boundary.
pub pn operate(node, request) { return radiant.physics(node, request) }
