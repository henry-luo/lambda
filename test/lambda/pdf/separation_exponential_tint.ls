import color: lambda.doc.pdf.color

let tint = {FunctionType: 2, Domain: [0, 0.5], Range: [0, 0.8, 0, 1, 0, 1],
    C0: [1, 1, 1], C1: [0, 0, 0], N: 2}
let ref = {type: "indirect_ref", object_num: 7, gen_num: 0}
let doc = {objects: [{object_num: 7, content: tint}]}
let page = {dict: {Resources: {ColorSpace: {
    spot: ["Separation", "Spot", "DeviceRGB", ref]}}}}

let samples = [color.from_ops_in_space(doc, page, "spot", [-0.5])^,
    color.from_ops_in_space(doc, page, "spot", [0.5])^,
    color.from_ops_in_space(doc, page, "spot", [1])^]
samples
