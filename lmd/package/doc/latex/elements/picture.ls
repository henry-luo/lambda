// latex/elements/picture.ls — Picture environment → SVG rendering
// Converts \begin{picture}(w,h) ... \end{picture} to inline SVG
//
// AST structure (direct parser): <picture <paragraph "(w,h)(x,y)" ...commands...>>.
// The picture's own size stays in the body text; every picture command keeps its
// arguments on itself, with argument_groups recording each group's raw text
// (S2.6.3–S2.6.5): <put> carries "(x,y)" as a parenthesized group and its body as
// children. LaTeX picture Y-axis is bottom-up; SVG is top-down — we flip Y coords.
//
// State is passed as 3 individual floats: sw (stroke-width), sc (scale), ht (height)
// to avoid map type inference issues in the transpiler.
//
// Coordinates are returned as ["x_str", "y_str"] string arrays to avoid
// the transpiler inferring [float, float] as a map type.

import util: lambda.doc.latex.util
import docmath: lambda.doc.math.math

// ============================================================
// Coordinate parsing — returns ["x", "y"] string arrays
// ============================================================

// parse "(x,y)" → ["x_str", "y_str"] or null
pub fn parse_coord(text) any^ {
    if (text == null) { null }
    else {
        let t = trim(text)
        let lp = index_of(t, "(")
        let rp = index_of(t, ")")
        if (lp == null or rp == null) { null }
        else {
            let inner = slice(t, lp + 1, rp)
            let parts = split(inner, ",")
            if (len(parts) < 2) { null }
            else { [trim(parts[0]), trim(parts[1])] }
        }
    }
}

// get float from coord string pair
fn coord_x(coord) any^ { parse_num(coord[0]) }
fn coord_y(coord) any^ { parse_num(coord[1]) }

// helpers to avoid transpiler map-inference on if-expr
fn pic_dim(wh, idx, def) any^ {
    if (wh == null) { def }
    else { parse_num(wh[idx]) }
}
fn safe_int(v) {
    if (v == null) { 0 }
    else { v }
}
fn strip_unit(t) any^ {
    if (ends_with(t, "mm")) { slice(t, 0, len(t) - 2) }
    else if (ends_with(t, "pt")) { slice(t, 0, len(t) - 2) }
    else if (ends_with(t, "cm")) { slice(t, 0, len(t) - 2) }
    else { t }
}

// parse "(x1,y1)(x2,y2)" → [[x,y], [x,y]]
fn parse_two_coords(text) any^ {
    if (text == null) { [] }
    else {
        let t = trim(text)
        let first_rp = index_of(t, ")")
        if (first_rp == null) { [] }
        else {
            let c1 = parse_coord(slice(t, 0, first_rp + 1))
            let rest = slice(t, first_rp + 1, len(t))
            let c2 = parse_coord(rest)
            if (c1 == null) { [] }
            else if (c2 == null) { [c1] }
            else { [c1, c2] }
        }
    }
}

// parse "(x1,y1)(x2,y2)(x3,y3)" → list of [x,y] arrays
fn parse_three_coords(text) any^ {
    if (text == null) { [] }
    else { extract_all_coords(trim(text), 0, []) }
}

fn extract_all_coords(text, start, acc) any^ {
    if (start >= len(text)) { acc }
    else {
        let lp = index_of(slice(text, start, len(text)), "(")
        if (lp == null) { acc }
        else {
            let abs_lp = start + lp
            let rp = index_of(slice(text, abs_lp, len(text)), ")")
            if (rp == null) { acc }
            else {
                let abs_rp = abs_lp + rp
                let c = parse_coord(slice(text, abs_lp, abs_rp + 1))
                if (c != null) { extract_all_coords(text, abs_rp + 1, acc ++ [c]) }
                else { extract_all_coords(text, abs_rp + 1, acc) }
            }
        }
    }
}

fn parse_num(s) any^ {
    if (s == null or s == "") { 0.0 }
    else {
        let v = float(s)
        if (v != null) { v }
        else {
            let iv = int(s)
            if (iv != null) { float(iv) }
            else { 0.0 }
        }
    }
}

// ============================================================
// SVG generation — main entry point
// ============================================================

pub fn render_picture(el, unitlength_str = null) any^ {
    if (len(el) > 0 and el[0] is element) { render_picture_para(el[0], unitlength_str) }
    else { render_picture_para(el, unitlength_str) }
}

fn render_picture_para(para, unitlength_str) {
    let n = len(para)
    if (n == 0) {
        <svg class: "latex-picture">
    } else {
        let size_text = find_first_text(para, 0, n)
        let coords = parse_two_coords(size_text)
        let wh = if (len(coords) >= 1) coords[0] else null
        let offset = if (len(coords) >= 2) coords[1] else null
        let w = pic_dim(wh, 0, 100.0)
        let h = pic_dim(wh, 1, 100.0)
        let ox = pic_dim(offset, 0, 0.0)
        let oy = pic_dim(offset, 1, 0.0)
        let sc = unitlength_to_scale(unitlength_str)
        let svg_w = w * sc
        let svg_h = h * sc
        let vb = "0 0 " ++ fmt(svg_w) ++ " " ++ fmt(svg_h)

        let start_idx = find_first_command_idx(para, 0, n)
        let svg_children = process_commands(para, start_idx, n, 0.4, sc, h, ox, oy, []);

        <svg class: "latex-picture",
             xmlns: "http://www.w3.org/2000/svg",
             viewBox: vb,
             width: fmt(svg_w) ++ "px",
             height: fmt(svg_h) ++ "px",
            for child in svg_children { child }
        >
    }
}

fn get_paragraph(el) {
    if (len(el) > 0 and el[0] is element) { el[0] }
    else { el }
}

fn find_first_text(el, i, n) any^ {
    if (i >= n) { "" }
    else {
        let child = el[i]
        if (child is string and contains(trim(child), "(")) { trim(child) }
        else { find_first_text(el, i + 1, n) }
    }
}

fn find_first_command_idx(el, i, n) any^ {
    if (i >= n) { n }
    else {
        let child = el[i]
        if (child is element) {
            let tag = string(name(child))
            if (tag == "put" or tag == "multiput" or tag == "qbezier" or
                tag == "thicklines" or tag == "thinlines" or tag == "linethickness") { i }
            else { find_first_command_idx(el, i + 1, n) }
        } else { find_first_command_idx(el, i + 1, n) }
    }
}

// ============================================================
// Command processing — walk flat sibling list
// sw=stroke_width, sc=scale, ht=picture_height, ox/oy=origin offset
// ============================================================

fn process_commands(para, i, n, sw, sc, ht, ox, oy, acc) any^ {
    if (i >= n) { acc }
    else {
        let child = para[i]
        if (child is element) {
            let tag = string(name(child))
            if (tag == "put") {
                let coord = paren_coord(child, 0)
                if (coord != null) {
                    let body = command_body(child)
                    let svg_els = render_put_body(body, 0, len(body), coord_x(coord) - ox,
                        coord_y(coord) - oy, sw, sc, ht, [])
                    process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc ++ svg_els)
                } else { process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc) }
            }
            else if (tag == "multiput") {
                let start = paren_coord(child, 0)
                let step = paren_coord(child, 1)
                let count = safe_int(int(required_text(child, 0)) ^ { null })
                if (start != null and step != null) {
                    let body = parsed_body(required_text(child, 1))
                    let svg_els = build_multiput(coord_x(start) - ox, coord_y(start) - oy,
                        coord_x(step), coord_y(step), count, body, sw, sc, ht, 0, [])
                    process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc ++ svg_els)
                } else { process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc) }
            }
            else if (tag == "qbezier") {
                let p0 = paren_coord(child, 0)
                let p1 = paren_coord(child, 1)
                let p2 = paren_coord(child, 2)
                if (p0 != null and p1 != null and p2 != null) {
                    let svg_el = make_qbezier(
                        coord_x(p0) - ox, coord_y(p0) - oy,
                        coord_x(p1) - ox, coord_y(p1) - oy,
                        coord_x(p2) - ox, coord_y(p2) - oy,
                        sw, sc, ht)
                    process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc ++ [svg_el])
                } else { process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc) }
            }
            else if (tag == "thicklines") {
                process_commands(para, i + 1, n, 0.8, sc, ht, ox, oy, acc)
            }
            else if (tag == "thinlines") {
                process_commands(para, i + 1, n, 0.4, sc, ht, ox, oy, acc)
            }
            else if (tag == "linethickness") {
                let thick = parse_length(required_text(child, 0))
                process_commands(para, i + 1, n, thick, sc, ht, ox, oy, acc)
            }
            else { process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc) }
        } else { process_commands(para, i + 1, n, sw, sc, ht, ox, oy, acc) }
    }
}

// ============================================================
// Command arguments — the direct parser's argument_groups
// ============================================================

fn group_texts(el, kind) {
    let groups = el.argument_groups
    if (groups == null) [] else [for (group in groups where group.kind == kind) group.raw]
}

// the index-th "(x,y)" argument of a picture command
fn paren_coord(el, index) any^ {
    let raws = group_texts(el, "parenthesized")
    if (index < len(raws)) parse_coord("(" ++ raws[index] ++ ")") else null
}

fn required_text(el, index) any^ {
    let raws = group_texts(el, "required")
    if (index < len(raws)) trim(raws[index]) else ""
}

fn optional_text(el, index) any^ {
    let raws = group_texts(el, "optional")
    if (index < len(raws)) trim(raws[index]) else null
}

// \put's body: its parsed children after the coordinate group
fn command_body(el) {
    [for (item in util.command_args(el) where ((not (item is element and
        (string(name(item)) == "paren_group" or string(name(item)) == "brack_group"))) ^ { false })) item]
}

// \multiput's body sits after its count among the children, so parse its raw text
fn parsed_body(raw) {
    if (raw == "") []
    else {
        let ast = parse(raw, "latex") ^ { null }
        if (ast == null) []
        else [for (top in util.command_args(ast), item in
            (((if (top is element and string(name(top)) == "paragraph") util.command_args(top)
             else [top])) ^ { [] })) item]
    }
}

// ============================================================
// Rendering \put body — walk children of curly_group
// px,py = position, sw/sc/ht = state
// ============================================================

fn render_put_body(body, i, n, px, py, sw, sc, ht, acc) any^ {
    if (i >= n) { acc }
    else {
        let child = body[i]
        if (child is element) {
            let tag = string(name(child))
            if (tag == "line" or tag == "vector") {
                let dir = paren_coord(child, 0)
                if (dir != null) {
                    let length = parse_num(required_text(child, 0))
                    let svg_els = if (tag == "line")
                        [make_line(px, py, coord_x(dir), coord_y(dir), length, sw, sc, ht)]
                        else make_vector(px, py, coord_x(dir), coord_y(dir), length, sw, sc, ht)
                    render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc ++ svg_els)
                } else { render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc) }
            }
            else if (tag == "circle") {
                let diam = parse_num(required_text(child, 0))
                let svg_el = make_circle(px, py, diam, child.starred == true, sw, sc, ht)
                render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc ++ [svg_el])
            }
            else if (tag == "oval") {
                let size = paren_coord(child, 0)
                if (size != null) {
                    let svg_el = make_oval(px, py, coord_x(size), coord_y(size),
                        optional_text(child, 0), sw, sc, ht)
                    render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc ++ [svg_el])
                } else { render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc) }
            }
            else if (tag == "inline_math" or tag == "display_math") {
                let svg_el = make_math(px, py, child, sc, ht)^
                render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc ++ [svg_el])
            }
            else { render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc) }
        }
        else if (child is string) {
            let t = trim(child)
            if (t != "") {
                let svg_el = make_text(px, py, t, sc, ht)
                render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc ++ [svg_el])
            } else { render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc) }
        }
        else { render_put_body(body, i + 1, n, px, py, sw, sc, ht, acc) }
    }
}

// ============================================================
// \multiput — iterative expansion
// ============================================================

fn build_multiput(px, py, dx, dy, count, body, sw, sc, ht, i, acc) any^ {
    if (i >= count) { acc }
    else {
        let svg_els = render_put_body(body, 0, len(body), px, py, sw, sc, ht, [])
        build_multiput(px + dx, py + dy, dx, dy, count, body, sw, sc, ht, i + 1, acc ++ svg_els)
    }
}

// ============================================================
// SVG element builders — all take individual float params
// ============================================================

fn flip_y(y, ht) { ht - y }
fn cx(x, sc) { x * sc }
fn cy(y, ht, sc) { flip_y(y, ht) * sc }

fn make_line(px, py, dx, dy, length, sw, sc, ht) {
    let x2 = px + line_dx(dx, length)
    let y2 = py + line_dy(dx, dy, length);
    <line x1: fmt(cx(px, sc)), y1: fmt(cy(py, ht, sc)),
          x2: fmt(cx(x2, sc)), y2: fmt(cy(y2, ht, sc)),
          stroke: "black", 'stroke-width': fmt(sw), fill: "none">
}

// draw an arrowhead triangle at tip (tx,ty) pointing in direction (ddx,ddy)
fn make_arrowhead(tx, ty, ddx, ddy) {
    let len = math.sqrt(ddx * ddx + ddy * ddy)
    if (len == 0.0) { <g> }
    else {
        let ux = ddx / len
        let uy = ddy / len
        let sz = 5.0
        // base of arrowhead, offset back from tip
        let bx = tx - ux * sz
        let by = ty - uy * sz
        // perpendicular offsets for the two base corners
        let px1 = bx - uy * sz * 0.4
        let py1 = by + ux * sz * 0.4
        let px2 = bx + uy * sz * 0.4
        let py2 = by - ux * sz * 0.4
        let pts = fmt(tx) ++ "," ++ fmt(ty) ++ " " ++
                  fmt(px1) ++ "," ++ fmt(py1) ++ " " ++
                  fmt(px2) ++ "," ++ fmt(py2);
        <polygon points: pts, fill: "black">
    }
}

fn make_vector(px, py, dx, dy, length, sw, sc, ht) {
    let x2 = px + line_dx(dx, length)
    let y2 = py + line_dy(dx, dy, length)
    let sx1 = fmt(cx(px, sc))
    let sy1 = fmt(cy(py, ht, sc))
    let sx2 = fmt(cx(x2, sc))
    let sy2 = fmt(cy(y2, ht, sc))
    let arrow = make_arrowhead(cx(x2, sc), cy(y2, ht, sc), cx(x2, sc) - cx(px, sc), cy(y2, ht, sc) - cy(py, ht, sc));
    [<line x1: sx1, y1: sy1, x2: sx2, y2: sy2,
           stroke: "black", 'stroke-width': fmt(sw), fill: "none">,
     arrow]
}

fn line_dx(dx, length) {
    if (dx > 0.0) { length }
    else if (dx < 0.0) { 0.0 - length }
    else { 0.0 }
}

fn line_dy(dx, dy, length) {
    if (dx != 0.0) {
        let adx = if (dx > 0.0) dx else (0.0 - dx)
        dy * length / adx
    }
    else { line_dy_vert(dy, length) }
}

fn line_dy_vert(dy, length) {
    if (dy > 0.0) { length }
    else { 0.0 - length }
}

fn make_circle(px, py, diam, filled, sw, sc, ht) any^ {
    let r = diam * sc / 2.0
    if (filled) {
        <circle cx: fmt(cx(px, sc)), cy: fmt(cy(py, ht, sc)), r: fmt(r), fill: "black">
    } else {
        <circle cx: fmt(cx(px, sc)), cy: fmt(cy(py, ht, sc)), r: fmt(r),
                fill: "none", stroke: "black", 'stroke-width': fmt(sw)>
    }
}

fn make_oval(px, py, ow, oh, part, sw, sc, ht) {
    let ocx = cx(px, sc)
    let ocy = cy(py, ht, sc)
    let rx = ow * sc / 2.0
    let ry = oh * sc / 2.0
    if (part == null) {
        <ellipse cx: fmt(ocx), cy: fmt(ocy), rx: fmt(rx), ry: fmt(ry),
                 fill: "none", stroke: "black", 'stroke-width': fmt(sw)>
    } else {
        let d = build_oval_arc(ocx, ocy, rx, ry, part);
        <path d: d, fill: "none", stroke: "black", 'stroke-width': fmt(sw)>
    }
}

fn build_oval_arc(ocx, ocy, rx, ry, part) any^ {
    if (part == "t") {
        "M " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 1 " ++ fmt(ocx + rx) ++ " " ++ fmt(ocy)
    }
    else if (part == "b") {
        "M " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx + rx) ++ " " ++ fmt(ocy)
    }
    else if (part == "l") {
        "M " ++ fmt(ocx) ++ " " ++ fmt(ocy - ry) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx) ++ " " ++ fmt(ocy + ry)
    }
    else if (part == "r") {
        "M " ++ fmt(ocx) ++ " " ++ fmt(ocy - ry) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 1 " ++ fmt(ocx) ++ " " ++ fmt(ocy + ry)
    }
    else if (part == "tl") {
        "M " ++ fmt(ocx) ++ " " ++ fmt(ocy - ry) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy)
    }
    else if (part == "tr") {
        "M " ++ fmt(ocx + rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx) ++ " " ++ fmt(ocy - ry)
    }
    else if (part == "bl") {
        "M " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx) ++ " " ++ fmt(ocy + ry)
    }
    else if (part == "br") {
        "M " ++ fmt(ocx) ++ " " ++ fmt(ocy + ry) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 0 0 " ++ fmt(ocx + rx) ++ " " ++ fmt(ocy)
    }
    else {
        "M " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 1 1 " ++ fmt(ocx + rx) ++ " " ++ fmt(ocy) ++ " A " ++ fmt(rx) ++ " " ++ fmt(ry) ++ " 0 1 1 " ++ fmt(ocx - rx) ++ " " ++ fmt(ocy)
    }
}

fn make_qbezier(x1, y1, x2, y2, x3, y3, sw, sc, ht) {
    let d = "M " ++ fmt(cx(x1, sc)) ++ " " ++ fmt(cy(y1, ht, sc)) ++
            " Q " ++ fmt(cx(x2, sc)) ++ " " ++ fmt(cy(y2, ht, sc)) ++
            " " ++ fmt(cx(x3, sc)) ++ " " ++ fmt(cy(y3, ht, sc));
    <path d: d, fill: "none", stroke: "black", 'stroke-width': fmt(sw)>
}

fn make_text(px, py, text, sc, ht) {
    <text x: fmt(cx(px, sc)), y: fmt(cy(py, ht, sc)),
          'font-size': "14px", fill: "black",
        text
    >
}

// The picture coordinates locate the math baseline, while the typesetter reports em geometry.
fn make_math(px, py, node, sc, ht) any^ {
    let box = docmath.render_box(node.ast, {display: string(name(node)) == "display_math"})^
    let svg = box.element
    let size = 14.0
    let children = content(svg)^;
    <svg class: "latex-picture-math", x: fmt(cx(px, sc)),
        y: fmt(cy(py, ht, sc) - box.height * size),
        width: fmt(box.width * size), height: fmt((box.height + box.depth) * size),
        viewBox: svg.viewBox, overflow: "visible", fill: "currentColor",
        for child in children { child }>
}

// ============================================================
// Formatting helpers
// ============================================================

fn fmt(num) any^ {
    let rounded = float(int(num * 100.0)) / 100.0
    if (rounded == float(int(rounded))) { string(int(rounded)) }
    else { string(rounded) }
}

// Convert \unitlength string (e.g. "20.4mm", "5cm", "1in") to SVG scale factor.
// Scale = unitlength_in_mm * 10.0 (10 SVG pixels per millimeter).
// Default: 10.0 (assumes unitlength = 1mm).
fn unitlength_to_scale(ul_str) any^ {
    if (ul_str == null or ul_str == "") { 10.0 }
    else {
        let t = trim(ul_str)
        if (ends_with(t, "mm")) {
            let v = float(trim(slice(t, 0, len(t) - 2)))
            if (v != null) { v * 10.0 } else { 10.0 }
        }
        else if (ends_with(t, "cm")) {
            let v = float(trim(slice(t, 0, len(t) - 2)))
            if (v != null) { v * 100.0 } else { 10.0 }
        }
        else if (ends_with(t, "in")) {
            let v = float(trim(slice(t, 0, len(t) - 2)))
            if (v != null) { v * 254.0 } else { 10.0 }
        }
        else if (ends_with(t, "pt")) {
            let v = float(trim(slice(t, 0, len(t) - 2)))
            if (v != null) { v * 3.528 } else { 10.0 }
        }
        else {
            let v = float(t)
            if (v != null) { v * 10.0 } else { 10.0 }
        }
    }
}

fn parse_length(text) any^ {
    parse_length_inner(text, 0.4)
}

fn parse_length_inner(text, def) any^ {
    if (text == null) { def }
    else {
        let t = trim(text)
        let t2 = strip_unit(t)
        let v = float(trim(t2))
        float_or(v, def)
    }
}

fn float_or(v, def) {
    if (v != null) { v }
    else { def }
}
