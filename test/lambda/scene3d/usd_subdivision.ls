import usd: lambda.scene.usd
import stage: lambda.scene.stage
import poly: lambda.scene.polygon
let box=<mesh positions:[[-1,-1,-1],[1,-1,-1],[1,1,-1],[-1,1,-1],[-1,-1,1],[1,-1,1],[1,1,1],[-1,1,1]],
    faces:[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]],subdivision:'catmull-clark',
    uvs:[[0,0],[1,0],[1,1],[0,1]],uvIndices:[for (i in 0 to 5) *[0,1,2,3]]>
let tri=<mesh positions:[[0,0,0],[1,0,0],[0,1,0]],faces:[[0,1,2]],subdivision:'loop',boundary:'edge'>
let ridge=<mesh *:box,creases:[[0,1,10],[0,3,10]]>
let loaded=stage.project(usd.read_stage(usd.encode(ridge,'usdz')^)^,{levels:1})^
let refined=poly.prepare(box,{levels:1})^
let hole=poly.prepare(<mesh *:box,holes:[0]>,{levels:1})^;
[abs(refined.geometry.positions[0]+5/9)<1e-8,len(refined.faces),len(refined.geometry.uvs),
    len(poly.prepare(box)^.geometry.indices),len(poly.prepare(box,{cage:true})^.faces),
    len(hole.faces),contains(hole.faces,0)^];
[for (m in [<mesh *:box,corners:[[0,10]]>,ridge,<mesh *:box,subdivision:'bilinear'>,tri],
    let t=poly.prepare(m,{levels:1})^) slice(t.geometry.positions,0,3)];
[slice(loaded.geometry[0].geometry.positions,0,3),poly.prepare(<mesh *:box,subdivision:'loop'>) is error,
    poly.prepare(<mesh *:box,creases:[[0,6,1]]>) is error,poly.prepare(box,{levels:6}) is error]
let s=stage.compose(usd.from_scene(<mesh *:ridge,name:"Box">)^)^
let changed=stage.change_fields(s,null,"/Box",{creases:[],corners:[[0,10]],boundary:'edge'})^
let revised=stage.project(stage.compose(changed)^,{levels:1})^;
[revised.editable[1].boundary,revised.editable[1].corners,slice(revised.geometry[0].geometry.positions,0,3)];
fn close(a,b) => all([for (v in abs(a-b)) v<1e-8])
// A uniform bicubic patch reproduces quadratics with a 1/3 shift per axis.
let grid=<mesh positions:[for (y in 0 to 3) for (x in 0 to 3) [x,y,x*x+y*y]],faces:[for (y in 0 to 2) for (x in 0 to 2,let i=y*4+x) [i,i+1,i+5,i+4]],subdivision:'catmull-clark'>
let q=poly.limit(grid,4,0.2,0.3)^
let c=poly.limit(box,0,0,0)^
let centre=poly.limit(box,0,0.5,0.5)^;
[close(q.position,[1.2,1.3,1.2**2+1.3**2+2/3]),close(q.du,[1,0,2.4]),close(q.dv,[0,1,2.6]),
    close(c.position,[-0.5,-0.5,-0.5]),close(c.normal,[-1,-1,-1]/sqrt(3)),close(centre.normal,[0,0,-1])];
let a=poly.limit(box,0,0,0.37)^, b=poly.limit(box,2,0.37,0)^
let loop=poly.limit(tri,0,0.2,0.35)^
let delta=0.00001
let diff=(poly.limit(tri,0,0.2+delta,0.35)^.position-poly.limit(tri,0,0.2-delta,0.35)^.position)/(2*delta);
[close(a.position,b.position),close(a.normal,b.normal),close(loop.du,diff),
    close(poly.limit(ridge,0,0,0)^.position,[-2/3,-2/3,-1]),
    poly.limit(tri,0,0.8,0.8) is error,poly.limit(<mesh *:box,holes:[0]>,0,0,0) is error]
let semi=<mesh *:box,creases:[[0,1,2.5],[0,3,2.5]]>;
[for (shape in [box,semi,tri],let emitted=poly.prepare(shape,{levels:1,limit:true})^)
    close(slice(emitted.geometry.positions,0,3),poly.limit(shape,0,0,0)^.position)]
let hard=<mesh *:grid,creases:[[4,5,10],[5,6,10],[6,7,10]]>
let above=poly.limit(hard,4,0.35,0)^,below=poly.limit(hard,1,0.35,1)^;
[close(above.position,below.position),close(above.du,below.du),close(above.dv,[0,1,3]),close(below.dv,[0,1,1])]
