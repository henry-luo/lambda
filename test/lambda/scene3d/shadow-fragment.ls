// Optional shadow fragments require a shader caster and nonempty source.
import s: lambda.scene
fn stage(opts) any^ => <scene camera:"camera",s.camera({id:"camera"});
 s.mesh(s.plane(),s.shader_material("void main(){}","void main(){}",{},opts))>
fn valid(opts) any^ => s.validate(stage(opts)^)^ { false }
[valid({}),valid({'shadow-caster':true,'shadow-fragment':"void main(){}"}),
 valid({'shadow-fragment':"void main(){}"}),valid({'shadow-caster':true,'shadow-fragment':""}),
 valid({'shadow-caster':true,'shadow-fragment':42})]
