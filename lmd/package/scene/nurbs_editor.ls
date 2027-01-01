// S12.1.5v2: the session owns history. The viewport receives disposable meshes.
import dom
import n: .nurbs
import s: lambda.scene
import cam: .camera
import ui: .dom
import paths: lambda.io.path

fn sample(g,level) map^ {
    // The interactive control net creates an individual mesh per handle.
    if (len(g.points)>1024) raise error("NURBS editor supports up to 1024 handles")
    else n.tessellate(g,{*:n.recipes[level],anonymous:true})^
}
fn control_edges(g) array^ {
    if (g.type=='nurbs-curves') [for (i,num in g.curveVertexCounts,
        let offset=if (i==0) 0 else sum(slice(g.curveVertexCounts,0,i)))
        for (j in 0 to (num-2)) *[offset+j,offset+j+1]]
    else {
        let width=g.vVertexCount;
        [for (i,p in g.points) *[
            *(if ((i+1)%width != 0) [i,i+1] else []),
            *(if (i+width<len(g.points)) [i,i+width] else [])]]
    }
}
fn frame(g) map^ {
    let axes=[for (i in 0 to 2) [for (p in g.points) p[i]]]
    let lo=[for (a in axes) min(a)^],hi=[for (a in axes) max(a)^]
    let size=max(0.00001,max(cam.subtract(hi,lo))^)
    let center=cam.times(cam.add(lo,hi),0.5);
    {size:size,center:center}
}
fn pose(yaw,box) map => {position:cam.add(box.center,cam.times([sin(yaw),0.68,cos(yaw)],1.75*box.size)),
    target:box.center,near:0.005*box.size,far:20.0*box.size,fov:44.0}
fn number_field(key,title,v) element => <label title; <input id:"nurbs-"++key, type:"text", value:string(v)>>
fn action(id,title) element => <button type:"button",'data-operation':id,title>
fn handles(g,selected,size) array^ {
    let edges=control_edges(g)^
    let flat=[for (p in g.points) *p];
    [s.line_segments(s.geometry(flat,{indices:edges}),s.material('basic',{color:"#91bed4"}),{id:"nurbs-net",width:1.5})^,
        for (i,p in g.points) s.mesh(s.sphere(8,12),s.material('basic',{color:if (i==selected) "#ffc65b" else "#e1f6ff"}),
            {id:"nurbs-handle-"++string(i),position:p,scale:[size,size,size]})^]
}
fn surface(draw) element^ {
    let options={id:"nurbs-surface"}
    if (draw.topology=='mesh') s.mesh(draw.geometry,s.material('standard',{color:"#39bcb2",roughness:0.48,side:'double'}),options)^
    else s.line_segments(draw.geometry,s.material('basic',{color:"#39bcb2"}),{*:options,width:3.0})^
}
fn viewport(g,selected,yaw,draw,box) element^ =>
    s.scene([s.camera({id:"lens",*:pose(yaw,box)}),s.light('ambient',{intensity:0.42}),
        s.light('directional',{position:[2.0,5.0,3.0],intensity:1.1}),
        surface(draw)^,
        *handles(g,selected,0.029*box.size)^],{id:"nurbs-stage",width:760,height:470,camera:"lens",background:"#102438",
            style:"width:100%;display:block;height:auto;touch-action:none",viewBox:"0 0 760 470"})
fn display(g,selected,yaw,level,draw,box) element^ {
    let p=g.points[selected]
    let w=if (g.pointWeights==null) 1.0 else g.pointWeights[selected];
    <div class:"nurbs-work",
        viewport(g,selected,yaw,draw,box)^;
        <div class:"nurbs-bar",
            action("left","Orbit ←"); action("right","Orbit →");
            for (i in 0 to 2) action("level"++string(i),"L"++string(i));
            <span string(draw.primitives)++(if (draw.topology=='mesh') " triangles" else " segments")++" · L"++string(level)>>
        <div class:"nurbs-bar", <strong "Point "++string(selected+1)>
            number_field("x","X",p[0]); number_field("y","Y",p[1]); number_field("z","Z",p[2]);
            number_field("weight","Weight",w); action("apply","Apply")>
        <div class:"nurbs-bar",
            number_field("knot","Knot",0.5);
            if (g.type=='nurbs-patch') <span action("u","Insert U"); action("v","Insert V");
                action("clear","Clear trims")>
            else <span number_field("curve","Curve",1); action("t","Insert knot")>>
        if (g.type=='nurbs-patch') <div class:"nurbs-bar",
            number_field("width","Opening width %",28);
            number_field("height","Height %",34);
            action("hole",if (len(g["trimCurve:counts"])>0) "Replace trims" else "Cut opening")>>
}
fn owner(evt) => dom.closest(evt.target,".nurbs-editor")
pn field(root,key) {
    return float(dom.get_state(ui.node(root,"nurbs-"++key),"value"))^
}
pn change(root,g,selected,op,path) {
    if (op=="apply") {
        let xyz=[field(root,"x")^,field(root,"y")^,field(root,"z")^]
        let w=field(root,"weight")^
        let moved=n.update(g,{field:'point',index:selected,value:xyz})^
        return n.update(moved,{field:'weight',index:selected,value:w})^
    }
    if (op=="u" or op=="v" or op=="t") {
        let curve=if (op=="t") int(field(root,"curve")^) - 1 else 0
        return n.insert_knot(g,symbol(op),field(root,"knot")^,curve)^
    }
    if (op=="hole") {
        let u=if (g.uRange==null) g.uKnots[g.uOrder-1] else g.uRange[0]
        let v=if (g.vRange==null) g.vKnots[g.vOrder-1] else g.vRange[0]
        let w=(if (g.uRange==null) g.uKnots[g.uVertexCount] else g.uRange[1])-u
        let h=(if (g.vRange==null) g.vKnots[g.vVertexCount] else g.vRange[1])-v
        let x=field(root,"width")^/100.0,y=field(root,"height")^/100.0
        if (x<=0 or x>=1 or y<=0 or y>=1) { raise error("Specify percentages between 0 and 100") }
        let a=u+w*(1-x)*0.5,b=u+w*(1+x)*0.5
        let c=v+h*(1-y)*0.5,d=v+h*(1+y)*0.5
        return n.trim(g,[[[u,v],[u+w,v],[u+w,v+h],[u,v+h]],[[a,c],[a,d],[b,d],[b,c]]])^
    }
    if (op=="clear") { return n.trim(g,[])^ }
    let ext=if (op=="read-usda") "usda" else if (op=="read-usdz") "usdz" else "mark"
    return n.read(path++"."++ext,ext)^
}

// Keep only this revision's requested LODs. History stores analytic geometry.
fn cached(level,draw,prior=null) array => [for (i in 0 to 2) if (i==level) draw else if (prior!=null) prior[i] else null]
fn committed(history,cursor,g) array^ => [*slice(history,max(0,cursor-30),cursor+1),g]
pn preview(root,g,index,draw) {
    let target=dom.query_selector(root,"#nurbs-surface geometry")
    for (key in ["positions","normals","uvs","indices"] where draw.geometry[key]!=null) ui.attr(target,key,draw.geometry[key])^
    ui.attr(dom.query_selector(root,"#nurbs-net geometry"),"positions",[for (p in g.points) *p])^
    ui.attr(ui.node(root,"nurbs-handle-"++string(index)),"position",g.points[index])^
}
view <nurbs_session> state history:[~.geometry],cursor:0,selected:0,yaw:0.55,level:1,drag:null,cache:~.initial,box:~.bounds {
    <div class:"nurbs-editor",
        <div class:"nurbs-bar",
            action("undo","Undo"); action("redo","Redo"); action("save","Save Mark"); action("open","Reopen");
            action("usda","Export USDA"); action("read-usda","Open USDA");
            action("usdz","Export USDZ"); action("read-usdz","Open USDZ");
            if (history[cursor].type=='nurbs-patch') action("glb","Bake GLB")>
        display(history[cursor],selected,yaw,level,cache[level],box) ^ { <p "Cannot prepare this surface at the selected level."> };
        <p id:"nurbs-message","Drag a point or enter coordinates. Click a surface to read its U and V parameters.">>
}
on click(evt) {
    let root=owner(evt),op=dom.get_attribute(evt.target,"data-operation")
    if (op==null or drag!=null) { return 'pass' }
    if (op=="left" or op=="right") { yaw=yaw+(if (op=="left") -0.3 else 0.3); return 'handled' }
    if (starts_with(op,"level")^) {
        let next=int(slice(op,5,6))
        if (cache[next]==null) {
            let ready=sample(history[cursor],next)
            if (ready is error) { ui.text(root,"nurbs-message",ready.message)^; return 'handled' }
            cache=cached(next,ready^,cache)
        }
        level=next
        return 'handled'
    }
    if (op=="undo" or op=="redo") {
        let next=max(0,min(len(history)-1,cursor+(if (op=="undo") -1 else 1)))
        let ready=sample(history[next],level)
        if (ready is error) { ui.text(root,"nurbs-message",ready.message)^; return 'handled' }
        cache=cached(level,ready^)
        box=frame(history[next])^
        cursor=next
        selected=0
        return 'handled'
    }
    if (op=="save" or op=="usda" or op=="usdz" or op=="glb") {
        let ext=if (op=="save") "mark" else op
        let path=~.base++"."++ext
        let encoded=if (op=="glb") format(s.scene([s.camera({id:"lens",*:pose(yaw,box)}),
            surface(cache[level])^],{camera:"lens"}),'glb') else n.encode(history[cursor],ext)
        if (encoded is error) { ui.text(root,"nurbs-message",encoded.message)^; return 'handled' }
        let written=output(encoded^,path,{atomic:true})
        ui.text(root,"nurbs-message",if (written is error) written.message else "Saved "++path)^
        return 'handled'
    }
    let candidate=change(root,history[cursor],selected,op,~.base)
    if (candidate is error) { ui.text(root,"nurbs-message",candidate.message)^; return 'handled' }
    let ready=sample(candidate^,level)
    if (ready is error) { ui.text(root,"nurbs-message",ready.message)^; return 'handled' }
    cache=cached(level,ready^)
    history=committed(history,cursor,candidate^)^
    cursor=len(history)-1
    if (op!="apply") { selected=0 }
    if (op=="open" or op=="read-usda" or op=="read-usdz") { box=frame(candidate^)^ }
    return 'handled'
}
on pointerdown(evt) {
    let stage=dom.closest(evt.target,"#nurbs-stage")
    if (drag!=null or stage==null or evt.button!=0) { return 'pass' }
    let bounds=dom.bounding_box(stage)
    let lens=cam.prepare(pose(yaw,box),bounds.width,bounds.height)^
    let picks=[for (i,p in history[cursor].points,let q=cam.project(lens,p),
        let dx=evt.clientX-bounds.x-q.x,let dy=evt.clientY-bounds.y-q.y,
        let d=dx*dx+dy*dy where (q.visible and d<=196)^) {index:i,q:q,d:d}]
    if (len(picks)==0) {
        if (cache[level].topology!='mesh') { return 'pass' }
        let ray=cam.ray(lens,evt.clientX-bounds.x,evt.clientY-bounds.y)
        let point=n.snap(history[cursor],cache[level],ray)^
        if (point==null) { return 'pass' }
        ui.text(owner(evt),"nurbs-message","Surface   u = "++string(point.u)++"   v = "++string(point.v))^
        return 'handled'
    }
    let best=reduce(picks,(a,b)=>if (a.d<=b.d) a else b)
    drag={pointer:evt.pointerId,index:best.index,q:best.q,x:evt.clientX,y:evt.clientY,lens:lens}
    dom.set_pointer_capture(stage,evt.pointerId)
    return 'handled'
}
on pointermove(evt) {
    if (drag==null or drag.pointer!=evt.pointerId) { return 'pass' }
    let root=owner(evt)
    let p=cam.unproject(drag.lens,drag.q.x+evt.clientX-drag.x,drag.q.y+evt.clientY-drag.y,drag.q.depth)^
    let candidate=n.update(history[cursor],{field:'point',index:drag.index,value:p})
    if (candidate is error) { return 'handled' }
    let draw=sample(candidate^,2)
    if (draw is error) { return 'handled' }
    preview(root,candidate^,drag.index,draw^)^
    return 'handled'
}
on pointerup(evt) {
    if (drag==null or drag.pointer!=evt.pointerId) { return 'pass' }
    let dx=evt.clientX-drag.x,dy=evt.clientY-drag.y
    selected=drag.index
    if (dx*dx+dy*dy>4) {
        let p=cam.unproject(drag.lens,drag.q.x+dx,drag.q.y+dy,drag.q.depth)^
        let candidate=n.update(history[cursor],{field:'point',index:drag.index,value:p})
        if (not (candidate is error)) {
            let ready=sample(candidate^,level)
            if (not (ready is error)) {
                cache=cached(level,ready^)
                history=committed(history,cursor,candidate^)^
                cursor=len(history)-1
                drag=null
                return 'handled'
            }
        }
    }
    preview(owner(evt),history[cursor],drag.index,cache[level])^
    drag=null
    return 'handled'
}
on pointercancel(evt) {
    if (drag==null or drag.pointer!=evt.pointerId) { return 'pass' }
    preview(owner(evt),history[cursor],drag.index,cache[level])^
    drag=null
    return 'handled'
}

pub fn editor(g,base) element^ {
    let initial=cached(1,sample(g,1)^)
    apply(<nurbs_session geometry:g,base:base,initial:initial,bounds:frame(g)^>)^
}

pub fn page(g,base,title,nav=null) element^ =>
    <html <head <title title>
        if (nav!=null) <link rel:"stylesheet",href:"demo.css">;
        <style "
    body {background:#091724;color:#e5f4fa;font:15px sans-serif}
    main {max-width:880px;margin:24px auto;padding:0 18px}
    h1 {font-size:32px;margin:22px 0 12px}
    .nurbs-bar {display:flex;gap:10px;align-items:center;flex-wrap:wrap;padding:10px 0}
    .nurbs-bar label {display:flex;align-items:center;gap:6px;margin-right:14px}
    .nurbs-bar button,.nurbs-bar input {padding:8px 12px;border-radius:6px;border:1px solid #385870;background:#17334b;color:#edfaff}
    .nurbs-bar input {box-sizing:border-box;width:86px;background:#102438}
    .nurbs-bar button:hover {background:#205577}
    .nurbs-bar span,#nurbs-message {color:#7cdbd1}
    .nurbs-bar span button {margin-right:6px}
    ">>
    <body <main nav; <h1 title> editor(g,base)^>>>

// Direct file viewing writes edited copies beside the source.
pub fn render_document_file(source,options=null) element^ {
    let g=n.read(source,'auto')^
    page(g,source++".edited",paths.basename(source)^)^
}
