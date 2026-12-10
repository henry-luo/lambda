// S12.1.1v3 / D9.3.4: ordered color passes are pure data; Radiant owns execution.
pub fn chain(children) element => <postprocessing *children>
pub fn effect(kind, options = {}) element => <effect type: kind, *: options>
pub fn shader(fragment, uniforms = {}, options = {}) element =>
    <effect type: 'shader', fragment: fragment, uniforms: uniforms, *: options>
// SH16: a texture of the chain that one shader effect writes (its `output`) and later effects sample by ID
pub fn target(id, options = {}) element => <target id: id, *: options>
