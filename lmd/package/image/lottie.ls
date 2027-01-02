// D9.3.4: evaluate Bodymovin JSON as Lambda data and draw ordinary SVG.
import dom
import c: lambda.slide.common
import color: lambda.color
import prop: lambda.image.lottie.property
import shape: lambda.image.lottie.shape

fn checked(doc) map^ {
    if (not (doc is map) or not (doc.layers is array) or not c.finite(doc.fr) or doc.fr <= 0 or
        not c.finite(doc.ip) or not c.finite(doc.op) or doc.op <= doc.ip or
        not c.finite(doc.w) or not c.finite(doc.h) or doc.w <= 0 or doc.h <= 0)
        raise error("lottie: expected layers, positive w/h/fr and an increasing ip/op interval")
    else doc
}
pub fn decode(data) map^ => checked(if (data is map) data else parse(data,'json')^)^
pub fn read(path) map^ => checked(input(path,'json')^)^
pub fn duration(doc) any^ {
    let animation = checked(doc)^;
    (animation.op-animation.ip)*1000.0/animation.fr
}

fn find_asset(doc,id) map^ {
    let asset = [for (a in doc.assets where (a.id == id)^) a][0]
    if (asset == null) raise error("lottie: missing asset " ++ string(id)) else asset
}
fn bitmap(asset) element^ {
    let uri = asset.p
    if (not (uri is string) or not any([for (mime in ["png","jpeg","webp","gif"])
        starts_with(uri,"data:image/" ++ mime ++ ";base64,")]))
        raise error("lottie: image assets require embedded raster data")
    else <image width:asset.w, height:asset.h, href:uri>
}

fn text_layer(layer,t) element^ {
    let keys = layer.t.d.k
    let style = [for (key in keys where (key.t == null or key.t <= t)^) key.s][last]
    let lines = split(replace(style.t,"\r","\n"),"\n")
    let align = c.value(["start","end","middle"][style.j],"start");
    <text 'font-size':style.s, 'font-family':style.f, 'text-anchor':align, fill:color.hex(c.value(style.fc,[0,0,0])),
        *[for (j,line in lines) <tspan x:0, y:j*c.value(style.lh,style.s), line>]>
}

// Parent transforms affect children even outside the parent's own visibility interval.
fn placement(layers,layer,t,seen) any^ {
    let local = prop.transform(layer.ks,t)^
    if (layer.parent == null) local
    else if (len(seen) >= 48 or layer.parent in seen) raise error("lottie: invalid layer parent chain")
    else {
        let parent = [for (candidate in layers where (candidate.ind == layer.parent)^) candidate][0]
        if (parent == null) raise error("lottie: missing parent layer")
        else trim(placement(layers,parent,t,[*seen,layer.parent])^ ++ " " ++ local)
    }
}

fn layer_content(doc,layer,t,id,ancestors) element^ {
    if (layer.ddd == 1 or layer.hasMask == true or len(layer.masksProperties) > 0 or
        (layer.tt != null and layer.tt != 0) or len(layer.ef) > 0)
        raise error("lottie: unsupported 3D, mask, matte or layer effect")
    else if (layer.ty == 4) shape.group(layer.shapes,t,id)^
    else if (layer.ty == 1) <rect width:layer.sw, height:layer.sh, fill:color.hex(color.parse(layer.sc)^)>
    else if (layer.ty == 2) bitmap(find_asset(doc,layer.refId)^)^
    else if (layer.ty == 5) text_layer(layer,t)^
    else if (layer.ty == 0) {
        let asset = find_asset(doc,layer.refId)^
        let stretch = c.value(layer.sr,1)
        if (stretch == 0 or len(ancestors) >= 32 or layer.refId in ancestors or not (asset.layers is array))
            raise error("lottie: invalid nested composition")
        else {
            let local = if (layer.tm != null) prop.value(layer.tm,t)^ * doc.fr else (t-c.value(layer.st,0))/stretch;
            <svg width:c.value(layer.w,doc.w), height:c.value(layer.h,doc.h), overflow:"hidden",
                *layers_at(doc,asset.layers,local,id,[*ancestors,layer.refId])^>
        }
    } else raise error("lottie: unsupported layer type " ++ string(layer.ty))
}
fn layers_at(doc,layers,t,id,ancestors) array^ {
    [for (j,layer in reverse(layers) where (layer.hd != true and layer.ty != 3 and
        (layer.ip == null or t >= layer.ip) and (layer.op == null or t < layer.op))^)
        <g transform:placement(layers,layer,t,[])^, opacity:prop.opacity(layer.ks.o,t)^,
            layer_content(doc,layer,t,id++"-l"++string(j),ancestors)^>]
}

// Frame indices are relative to ip. The composition's out point is exclusive.
pub fn frame(doc,index=0,options={}) element^ {
    let animation = checked(doc)^
    let prefix = c.value(options.id,"lottie")
    if (not c.finite(index) or index < 0 or index >= animation.op-animation.ip)
        raise error("lottie: frame outside the composition")
    else if (not c.instance_id(prefix)) raise error("lottie: invalid SVG id prefix")
    else <svg xmlns:"http://www.w3.org/2000/svg", width:c.value(options.width,animation.w),
        height:c.value(options.height,animation.h), viewBox:"0 0 " ++ prop.pair([animation.w,animation.h])^,
        fill:"none", style:"display:block", *layers_at(animation,animation.layers,animation.ip+index,prefix,[])^>
}

fn index_at(doc,elapsed,loops) any^ {
    let frames = doc.op-doc.ip
    let position = max(0,elapsed) * doc.fr / 1000.0
    if (not c.finite(elapsed)) raise error("lottie: expected elapsed milliseconds")
    else if (loops) position - frames * floor(position/frames)
    else min(position,ceil(frames)-1)
}
pub fn render(doc,elapsed_ms=0,options={}) element^ =>
    frame(doc,index_at(checked(doc)^,elapsed_ms,options.loop != false)^,options)^

// D10.1.7: the document clock drives sampling. The owner survives SVG replacement.
view <lottie_player> state start_time:null, shown:0, token:0 { ~.tree }
on render(evt) {
    if (evt.event_phase != 2) { return 'pass' }
    if (start_time == null) {
        start_time = evt.time_stamp
        token = dom.request_frame(evt.target,"lottie_frame")
    }
    return 'handled'
}
on lottie_frame(evt) {
    if (evt.event_phase != 2 or evt.detail != token) { return 'pass' }
    let elapsed = max(0,evt.time_stamp - start_time)
    let loops = ~.options.loop != false
    let index = floor(index_at(~.doc,elapsed,loops)^)
    if (index != shown) {
        let svg = frame(~.doc,index,~.options)^
        dom.set_inner_html(evt.target,format(svg,'xml')^)
        shown = index
    }
    if (loops or elapsed < duration(~.doc)^) {
        token = dom.request_frame(evt.target,"lottie_frame")
    }
    return 'handled'
}
pub fn player(doc,options={}) element^ {
    let first = frame(doc,0,options)^
    let source = <lottie_player doc:doc, options:options, tree:<div class:"lottie-player", first>>
    apply(source)
}
