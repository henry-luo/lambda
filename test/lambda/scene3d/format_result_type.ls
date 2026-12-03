import s: lambda.scene

fn glb_bytes(model: element) binary^ => format(model, 'glb')^
fn gltf_text(model: element) string^ => format(model, 'gltf')^
fn glb_options(model: element) binary^ => format(model, {type: 'glb'})^
fn json_options(model: element) string^ => format(model, {type: 'json', compact: true})^
fn dynamic_format(model: element, kind: symbol) string | binary | error => format(model, kind)^
fn dynamic_options(model: element, kind: symbol) string | binary | error => format(model, {type: kind})^
fn dynamic_source(value) string | binary | error => format(value, 'glb')^
fn date_pattern(value: datetime) string^ => format(value, 'glb')^
let model = s.scene([s.mesh(s.box(), s.material('basic'))]);
[type(glb_bytes(model)^), type(gltf_text(model)^),
    type(glb_options(model)^), type(json_options(model)^),
    type(dynamic_format(model, 'glb')^), type(dynamic_format(model, 'gltf')^),
    type(dynamic_options(model, 'glb')^), type(dynamic_source(model)^),
    type(dynamic_source(t'2024-01-01')^),
    type(date_pattern(t'2024-01-01')^)]
