// Shape lists paint back to front. Group transforms wrap their own geometry.
import p: .property
import c: lambda.slide.common
import color: lambda.color

fn vertex(pt, tangent) any^ => p.pair([pt[0]+tangent[0],pt[1]+tangent[1]])^
pub fn path_data(path) string^ {
    let n = len(path.v)
    let checked = if (n == 0 or len(path.i) != n or len(path.o) != n)
        raise error("lottie: invalid path tangents") else true
    let segments = [for (j, pt in path.v, let k = if (j + 1 == n) 0 else j + 1 where (path.c or k != 0)^)
        "C" ++ vertex(pt,path.o[j])^ ++ " " ++ vertex(path.v[k],path.i[k])^ ++ " " ++ p.pair(path.v[k])^]
    "M" ++ p.pair(path.v[0])^ ++ join(segments,"") ++ (if (path.c) "Z" else "")
}

fn star(item,t,pos) element^ {
    let count_points = int(round(p.value(item.pt,t)^))^
    let step_count = if (item.sy == 1) count_points * 2 else count_points
    let checked = if (step_count < 3 or step_count > 4096) raise error("lottie: invalid star point count") else true
    let rotation = (p.value(item.r,t,0)^ - 90) * math.pi / 180
    let outer = p.value(item["or"],t)^
    let inner = p.value(item.ir,t,outer)^
    let coords = [for (j in 0 to step_count - 1,
        let rad = if (j % 2 == 0) outer else inner,
        let angle = rotation + 2 * math.pi * j / step_count)
        p.pair([pos[0]+rad*math.cos(angle),pos[1]+rad*math.sin(angle)])^];
    <polygon points:join(coords," ")>
}

fn geometry(item,t) element^ {
    let pos = p.value(item.p,t,[0,0])^
    let size = p.value(item.s,t,[0,0])^
    if (item.ty == "rc")
        <rect x:pos[0]-size[0]/2, y:pos[1]-size[1]/2, width:size[0], height:size[1], rx:p.value(item.r,t,0)^>
    else if (item.ty == "el")
        <ellipse cx:pos[0], cy:pos[1], rx:size[0]/2, ry:size[1]/2>
    else if (item.ty == "sr") star(item,t,pos)^
    else if (item.ty == "sh") <path d:path_data(p.value(item.ks,t)^)^>
    else raise error("lottie: unsupported shape or modifier " ++ string(item.ty))
}

fn gradient(item,t,id) element^ {
    let a = p.value(item.s,t)^
    let b = p.value(item.e,t)^
    let values = p.value(item.g.k,t)^
    let n = item.g.p
    let checked = if (not (n is int) or n < 1 or n*4 > len(values)) raise error("lottie: invalid gradient") else true
    let stops = [for (j in 0 to n-1, let i = j*4)
        <stop offset:values[i], 'stop-color':color.hex([values[i+1],values[i+2],values[i+3]])>]
    if (item.t == 2) <radialGradient id:id, gradientUnits:"userSpaceOnUse", cx:a[0], cy:a[1],
        r:sqrt((a[0]-b[0])**2+(a[1]-b[1])**2), *stops>
    else <linearGradient id:id, gradientUnits:"userSpaceOnUse", x1:a[0], y1:a[1], x2:b[0], y2:b[1], *stops>
}

fn paint(item,t,id) map^ {
    let rgba = p.value(item.c,t,[0,0,0])^
    let opacity = p.opacity(item.o,t)^ * c.value(rgba[3],1)
    let ink = if (item.g != null) "url(#" ++ id ++ ")" else color.hex(rgba)
    if (item.ty == "fl" or item.ty == "gf")
        {fill:ink, 'fill-opacity':opacity, 'fill-rule':if (item.r == 2) "evenodd" else "nonzero"}
    else {
        let pattern = [for (dash in item.d where (dash.n != "o")^) string(p.value(dash.v,t)^)]
        let offset = [for (dash in item.d where (dash.n == "o")^) p.value(dash.v,t)^][0]
        {stroke:ink, 'stroke-opacity':opacity, 'stroke-width':p.value(item.w,t,1)^,
            'stroke-linecap':c.value(["butt","round","square"][item.lc-1],"butt"),
            'stroke-linejoin':c.value(["miter","round","bevel"][item.lj-1],"miter"),
            *:if (len(pattern) > 0) {'stroke-dasharray':join(pattern," "), 'stroke-dashoffset':c.value(offset,0)} else {}}
    }
}
pub fn group(items,t,id,depth=0) element^ {
    let checked = if (depth > 48 or not (items is array)) raise error("lottie: invalid or deeply nested shape group") else true
    let visible = [for (item in items where (item.hd != true)^) item]
    let tr = [for (item in visible where (item.ty == "tr")^) item][0]
    let paint_types = ["fl","st","gf","gs"]
    let paints = [for (item in visible where (item.ty in paint_types)) item]
    let styles = [for (j, item in paints) paint(item,t,id++"-"++string(j))^]
    let defs = [for (j, item in paints where (item.g != null)^) gradient(item,t,id++"-"++string(j))^]
    let children = [for (j, item in reverse(visible) where (item.ty != "tr" and not (item.ty in paint_types))^)
        if (item.ty == "gr") group(item.it,t,id++"-g"++string(j),depth+1)^ else geometry(item,t)^];
    <g transform:p.transform(tr,t)^, opacity:p.opacity(tr.o,t)^, *:map([for (style in styles, key,v in style) (key,v)]),
        if (len(defs) > 0) <defs *defs>;
        *children>
}
