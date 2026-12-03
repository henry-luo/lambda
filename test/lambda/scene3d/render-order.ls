// Mesh draw order admits finite numeric values only.
import s: lambda.scene
fn stage(order) any^ => <scene camera:"camera",s.camera({id:"camera"});
 <mesh 'render-order':order,s.plane();s.material()>>
fn valid(order) any^ => s.validate(stage(order)^)^ { false }
[valid(-2),valid(0),valid(2.5),valid("first")]
