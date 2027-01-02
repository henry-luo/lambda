import lottie: lambda.image.lottie

let file = "test/html/animation_lottie_fixture.json"
let doc = lottie.read(file)^
let initial = lottie.frame(doc)^
let group = initial[0][0][0]
; [doc.nm, lottie.duration(doc)^, lottie.decode(input(file,'binary')^)^.nm]
; [name(initial), initial.width, initial.height, initial.viewBox, initial[0].transform]
; [group.fill, name(group[0]), group[0].x, group[0].width]
; [lottie.frame(doc,10)^[0].transform, lottie.render(doc,1000)^[0].transform,
   lottie.render(doc,2000)^[0].transform,
   lottie.render(doc,3000,{loop:false})^[0].transform == lottie.frame(doc,19)^[0].transform]

// Absolute layer times, parent transforms, held values and the exclusive out point.
let base = lottie.decode("{\"w\":40,\"h\":30,\"fr\":10,\"ip\":5,\"op\":25,\"layers\":[]}")^
fn scene(layers,assets=[]) => {*:base,layers:layers,assets:assets}
let parent = {ty:3,ind:1,op:1,ks:{p:{k:[2,3]}}}
let solid = {ty:1,ind:2,sw:12,sh:6,sc:"#123456",ks:{p:{k:[{t:5,s:[4,8],h:1},{t:10,s:[9,7]}]}}}
let layered = scene([parent,{*:solid,parent:1,op:12}])
; [lottie.frame(layered,4)^[0].transform, lottie.frame(layered,5)^[0].transform,
   len(content(lottie.frame(layered,7)^)^)]
let nested = {ty:0,refId:"nested",st:5,sr:2}
let outer = scene([nested],[{id:"nested",layers:[solid]}])
; [lottie.frame(outer,10)^[0][0][0].transform, lottie.frame(outer)^[0][0][0][0].fill]
let caption = {ty:5,t:{d:{k:[{t:0,s:{t:"hello",s:15,f:"sans-serif",fc:[0,0,1],j:0}}]}}}
let image = {ty:2,refId:"icon"}
let mixed = lottie.frame(scene([caption,image],[{id:"icon",w:2,h:3,p:"data:image/png;base64,AAAA"}]))^
; [name(mixed[0][0]), mixed[0][0].width, mixed[1][0].fill, mixed[1][0][0][0]]

// Shape interpolation, gradient references and dashed stroke on the same group.
let line = {v:[[0,0],[10,5]],i:[[0,0],[-4,0]],o:[[4,0],[0,0]],c:false}
let path = {ty:"sh",ks:{k:[{t:5,s:[line]},{t:15,s:[{*:line,v:[[0,0],[20,5]]}]}]}}
let stroke = {ty:"st",w:{k:3},c:{k:[0,1,0]},d:[{n:"d",v:{k:4}},{n:"g",v:{k:2}}]}
let gradient = {ty:"gf",g:{p:2,k:{k:[0,1,0,0,1,0,0,1]}},s:{k:[0,0]},e:{k:[1,1]}}
let painted = lottie.frame(scene([{ty:4,shapes:[path,stroke,gradient]}]),5,{id:"test"})^[0][0]
; [painted.fill, painted.stroke, painted["stroke-dasharray"], painted[0][0].id, painted[1].d]

; [lottie.decode("{}") ^ {true}, lottie.duration({*:base,fr:0}) ^ {true},
   lottie.frame(doc,20) ^ {true}, lottie.frame(doc,-1) ^ {true}]
; [lottie.frame(scene([{*:solid,parent:2}])) ^ {true},
   lottie.frame(scene([nested],[{id:"nested",layers:[nested]}])) ^ {true},
   lottie.frame(scene([image],[{id:"icon",p:"external.png"}])) ^ {true},
   lottie.frame(scene([{ty:4,shapes:[{ty:"rp"}]}])) ^ {true}]
