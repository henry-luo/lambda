// D9.5.6v2: validate MToon rim factors and their shared texture reference.
import s: lambda.scene
fn scene(options) => s.scene([s.camera(),s.resources([s.texture("test/scene3d/assets/vrm/mtoon-shade.png",{id:"rim"})]),
    s.mesh(s.plane(),s.material('standard',options))])
let valid = scene({mtoon:true,'mtoon-rim':"#00ff00",'mtoon-rim-mix':0.5,'mtoon-rim-power':2.0,
    'mtoon-rim-lift':0.1,'mtoon-rim-texture':"rim"})
let invalid_power = s.validate(scene({mtoon:true,'mtoon-rim-power':-1})) ^ {^.message}
let invalid_mix = s.validate(scene({mtoon:true,'mtoon-rim-mix':2})) ^ {^.message}
let wrong_material = s.validate(scene({'mtoon-rim':"#ffffff"})) ^ {^.message}
let exported = format(valid,'glb') ^ {^.message};
[s.validate(valid)^,contains(invalid_power,"MToon"),contains(invalid_mix,"MToon"),
 contains(wrong_material,"MToon"),contains(exported,"MToon")]
;
// MatCap uses generated coordinates; a shared rim map still needs its authored UV set.
let geometry = s.geometry([-1.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0])
let texture = s.texture("test/scene3d/assets/vrm/mtoon-shade.png",{id:"sphere",'uv-set':1})
fn uvless(options) => s.scene([s.camera(),s.resources([texture]),s.mesh(geometry,s.material('standard',options))])
let cap = uvless({mtoon:true,'mtoon-matcap-texture':"sphere"})
let shared = uvless({mtoon:true,'mtoon-matcap-texture':"sphere",'mtoon-rim-texture':"sphere"})
let missing_uv = s.validate(shared) ^ {^.message};
[s.validate(cap)^,contains(missing_uv,"texture coordinate")]
;
// VRM blend queues reserve positive offsets for depth-writing materials.
let depth_queue = scene({mtoon:true,'alpha-mode':'blend','mtoon-zwrite':true,'mtoon-queue':9})
let ordinary_queue = scene({mtoon:true,'alpha-mode':'blend','mtoon-queue':-9})
let wrong_depth = s.validate(scene({mtoon:true,'alpha-mode':'blend','mtoon-zwrite':true,'mtoon-queue':-1})) ^ {^.message}
let wrong_blend = s.validate(scene({mtoon:true,'alpha-mode':'blend','mtoon-queue':1})) ^ {^.message}
let wrong_opaque = s.validate(scene({mtoon:true,'mtoon-queue':1})) ^ {^.message}
let fraction = s.validate(scene({mtoon:true,'alpha-mode':'blend','mtoon-queue':-0.5})) ^ {^.message}
let invalid_flag = s.validate(scene({mtoon:true,'mtoon-zwrite':"true"})) ^ {^.message}
let non_toon = s.validate(scene({'mtoon-zwrite':true})) ^ {^.message};
[s.validate(depth_queue)^,s.validate(ordinary_queue)^,contains(wrong_depth,"MToon"),
 contains(wrong_blend,"MToon"),contains(wrong_opaque,"MToon"),contains(fraction,"MToon"),
 contains(invalid_flag,"MToon"),contains(non_toon,"MToon")]
;
// Outline modes and factors have distinct validation and texture UV requirements.
let outline = scene({mtoon:true,'mtoon-outline-mode':'world','mtoon-outline-width':0.1,
    'mtoon-outline-mix':0.5,'mtoon-outline':"#ff0000",'mtoon-outline-texture':"rim"})
let bad_outline_mode = s.validate(scene({mtoon:true,'mtoon-outline-mode':'other'})) ^ {^.message}
let bad_outline_width = s.validate(scene({mtoon:true,'mtoon-outline-width':-1})) ^ {^.message}
let bad_outline_mix = s.validate(scene({mtoon:true,'mtoon-outline-mix':2})) ^ {^.message}
let bare_outline = s.validate(scene({'mtoon-outline-mode':'world'})) ^ {^.message};
[s.validate(outline)^,contains(bad_outline_mode,"MToon"),contains(bad_outline_width,"MToon"),
 contains(bad_outline_mix,"MToon"),contains(bare_outline,"MToon")]
;
let good_gi = scene({mtoon:true,'mtoon-gi-equalization':0.4})
let bad_gi = s.validate(scene({mtoon:true,'mtoon-gi-equalization':1.1})) ^ {^.message}
let non_toon_gi = s.validate(scene({'mtoon-gi-equalization':0.4})) ^ {^.message};
[s.validate(good_gi)^,contains(bad_gi,"MToon"),contains(non_toon_gi,"MToon")]
