// Immutable, per-render font facts. Resource reads stay in Lambda IO (D9.1.2).
import radiant
import sym: .symbols
import alphabet: .alphabet
import util: .util
import fallback: .fallback
import bundled: .bundled
import tex_metrics: .tex_metrics
import mhchem: .mhchem
import font_files: lambda.doc.font

pub let UNITS = 1000.0

// Keep the compatibility surface while conversion imports the pure mapping.
pub fn variant(ch, style) any^ => alphabet.variant(ch, style)
pub fn command_variant(cmd) any^ => alphabet.command_variant(cmd)
pub fn alphabet_alias(name) any^ => alphabet.alphabet_alias(name)
pub fn poor_bold_alias(name) => name == "bm" or name == "hm"

let SOURCE_ATTRS = {value:true, name:true, cmd:true, text:true, base:true,
    sub:true, sup:true, numer:true, denom:true, radicand:true, index:true,
    arg:true, content:true, body:true, left:true, right:true, above:true, below:true,
    label:true, over:true, under:true, delim:true, annotation:true, upper:true,
    lower:true, target:true, display:true, script:true, scriptscript:true, separator:true}

fn source_items(node, layout_only: bool = false) any^ {
    if (node is element and contains(['annotation','annotation-xml'],name(node))) []
    else if (node is array) node
    // chemistry is measured as the math its notation becomes.
    else if (node is element and name(node) == 'chemistry') mhchem.items(node)
    else if (node is element) {
        // Layout only needs glyph membership. Public queries retain the order
        // of SOURCE_ATTRS (S8.1.2v3).
        let attrs = if (layout_only) [for (key, value at node where SOURCE_ATTRS[string(key)] == true) value]
            else [for (key, value at SOURCE_ATTRS) node[string(key)]];
        [*attrs, *content(node)]
    } else []
}

// Keep glyph text and style markers in one traversal of the formula.
fn collect(node, styles: bool, layout_only: bool) any^ {
    if (node is string or node is symbol) {
        let text = string(node)
        let command = if (slice(text, 0, 1) == "\\") slice(text, 1, len(text)) else text;
        [text ++ (sym.lookup_symbol(text) or "") ++ (sym.get_accent(command) or "") ++
            (if (command == "KaTeX") "KATEX" else "")]
    } else {
        let verbatim = name(node) == 'verbatim'
        // Literal command spellings are text. Verbatim uses the mono face.
        let style = if (not styles) null else if (verbatim) "mono"
            else if (node is element) command_variant(string(node.cmd or node.name or "")) else null;
        [*if (style != null) [symbol(style)] else [],
            *[for (child in ((source_items(node, layout_only)) ^ { [] }),
                entry in ((collect(child, styles, layout_only)) ^ { [] })) entry],
            *if (verbatim and node.starred) ["␣"] else []]
    }
}

// Keep the CSS alias and style alongside measured geometry so SVG text selects the same face.
fn text_facts(facts, family) {
    if (facts == null) null
    else {*:facts, glyphs: [for (g in facts.glyphs) if (g == null) null else
        {*:g, text_family: family or g.font_family, text_weight: g.font_weight, text_style: g.font_style,
            text_size: facts.font_size}]}
}

fn measure(style, points, faces, family = null) any^ => text_facts(radiant.math_metrics(style, points, faces), family)

// D10.2.3: these TeX glyphs always use the same bundled faces, independent of
// the expression. Keep their immutable records with the bundled metrics.
fn bundled_tex_glyphs() map | error {
    let faces = bundled.faces()^
    let data = tex_metrics.delimiters()^
    let small = unique([*[for (r in data.recipes where ((len(r.small) > 0) ^ { false })) r.codepoint],
        *[for (r in data.arrow_symbols) r.codepoint]])
    let reaction = [ord("⇀"), ord("↽"), ord("↼"), ord("⇁")]
    let shapes = [for (name in sym.AMS_SHAPES) ord(sym.lookup_symbol(name))]
    {delimiter_data: data,
        delimiter_faces: [for (family in unique([for (p in data.pieces) p.family]))
            (let points = unique([for (p in data.pieces where p.family == family) p.codepoint]),
             {family: family, points: points,
                facts: measure({font_family: family, font_size: UNITS}, points, faces, family)})],
        delimiter_small_points: small,
        delimiter_small_facts: measure({font_family: "KaTeX_Main", font_size: UNITS}, small, faces, "KaTeX_Main"),
        reaction_points: reaction,
        reaction_facts: measure({font_family: "KaTeX_Main", font_size: UNITS}, reaction, faces, "KaTeX_Main"),
        ams_shape_points: shapes,
        ams_shape_facts: measure({font_family: "KaTeX_AMS", font_size: UNITS}, shapes, faces, "KaTeX_AMS"),
        tex: tex_metrics.load()^}
}

let TEX_GLYPHS = bundled_tex_glyphs()

pub fn prepare(ast, options, layout_only: bool = false) map | error {
    let core = options.notation == "mathml"
    let use_bundled = options.font_family == null and options.fonts == null
    let family = options.font_family or bundled.FAMILY
    let faces = if (options.fonts != null) options.fonts else if (options.font_family != null) null
        else bundled.faces()^
    let variant_families = if (use_bundled) bundled.VARIANT_FAMILIES else {sans: "sans-serif", mono: "monospace"}
    // One batch owns all glyphs used by this formula; no mutable last-font state.
    let collected = collect(ast, not core, layout_only)
    let source = join([for (part in collected where part is string) part], "")
    let source_chars = unique(split(source, ""))
    let closed_composites = if (use_bundled and not core) [for (ch in ((source_chars) ^ { [] })
        where ((sym.closed_integral_base(ch) != null) ^ { false })) ch] else []
    let components = util.str_join([for (ch in closed_composites) sym.closed_integral_base(ch) ++ "◯"],"")
    let chars = unique([*source_chars, *split(components ++ "()[]{}|‖⌈⌉⌊⌋⟨⟩√̂̃̄⃗̇̈⏞⏟←→↔⇀↽− /", ""),
        *if (core) [for (ch in ((source_chars) ^ { [] })) alphabet.decode(ch).character] else []])
    // Default math needs upright and auto alphabets. Add the styles requested
    // by the AST rather than measuring unused variants for each formula (D10.2.3).
    let requested = if (core) alphabet.MEASURED_STYLES
        else unique(["italic", *[for (part in collected where part is symbol) string(part)]])
    let point_styles = if (core or not layout_only) alphabet.MEASURED_STYLES
        else ["normal", *requested]
    let points = unique([for (ch in chars, point in alphabet.variant_points(ch, point_styles)^) point])
    let large_points = if (core) [] else [for (ch in sym.large_symbols() where ((contains(chars, ch)) ^ { false })) ord(ch)]
    let native = measure({font_family: family, font_size: UNITS}, points, faces, family)
    if (native == null) error("math: cannot read selected font: " ++ family)
    else {
    let facts = {*:native, constants: if (native.has_math) native.constants else fallback.constants(native.font_metrics)}
    // Ordinary fonts put italic/bold letters in separate faces, not Unicode math alphabets.
    // Only request style faces used by this formula; each query owns its font resources.
    // bold symbols also need an upright bold face; Core requests its own styles.
    let needed_styles = if (contains(requested, "bolditalic")) unique([*requested, "bold"]) else requested
    let style_faces = if (native.has_math) [] else [for (style in needed_styles where style != "normal")
        (let weight = if (style == "bold" or style == "bolditalic") 700 else 400,
         let slant = if (contains(["italic","bolditalic","sansitalic"],style)) "italic" else "normal",
         let style_family = variant_families[if (style == "sansitalic") "sans" else style] or family,
         {style: style, facts: measure({font_family: style_family, font_size: UNITS,
            font_weight: weight, font_style: slant}, points, faces, style_family)})]
    // Resolve only absent source characters; never replace a Latin variable with
    // a different font's mathematical-alphabet glyph just to obtain italics.
    // Composed symbols acquire only their bundled components, never a platform glyph.
    let fallback_points = [for (ch in chars where ((not contains(closed_composites, ch) and
        lookup({points: points}, native, ord(ch)) == null) ^ { false })) ord(ch)]
    let fallback_facts = if (len(fallback_points) == 0) null else
        measure({font_family: if (use_bundled) bundled.SYMBOL_FAMILIES else family,
            font_size: UNITS, fallback: true}, fallback_points, faces)
    let tex = if (use_bundled and not core) TEX_GLYPHS^ else
        {reaction_points: [], ams_shape_points: [], delimiter_faces: [], delimiter_small_points: []}
    if (facts.constants.script_percent_scale_down <= 0 or facts.constants.script_script_percent_scale_down <= 0)
        error("math: selected font has invalid script scale constants")
    else {*:tex, facts: facts, points: points, family: facts.font_family, core: core,
        font_metrics: facts.font_metrics, style_faces: style_faces,
        fallback_points: fallback_points, fallback_facts: fallback_facts, faces: faces,
        closed_composites: closed_composites,
        large_points: large_points,
        large_facts: if (use_bundled and len(large_points) > 0)
            measure({font_family:"KaTeX_Size2", font_size:UNITS}, large_points, faces, "KaTeX_Size2") else null}
    }
}

pub fn stylesheet(profile, body) any^ => font_files.stylesheet(profile.faces, body)

fn lookup(profile, facts, cp) any^ {
    let index = index_of(profile.points, cp)
    if (index != null) facts.glyphs[index] else null
}

// an AMS_SHAPES command's glyph: the AMS face's, or the ordinary glyph without the
// bundled faces
pub fn ams_shape(profile, cp) map | error {
    let shaped = if (profile.ams_shape_facts == null) null
        else lookup({points: profile.ams_shape_points}, profile.ams_shape_facts, cp)
    if (shaped != null) shaped else glyph(profile, cp)^
}

pub fn glyph(profile, cp) map | error {
    let result = lookup(profile, profile.facts, cp) or
        lookup({points: profile.reaction_points}, profile.reaction_facts, cp) or
        lookup({points: profile.fallback_points}, profile.fallback_facts, cp)
    if (result == null) error("math: selected font lacks glyph U+" ++ string(cp) ++ " (" ++ profile.family ++ ")")
    else result
}

// Matched TFM supplies the selected glyph's logical box and italic correction.
fn with_tex_metrics(g, m) => if (m == null) g else
    {*:g, advance:m.width, height:m.height, depth:m.depth, italic:m.italic}

fn tex_piece(profile, slot) map | error {
    let piece = [for (p in profile.delimiter_data.pieces where p.slot == slot) p][0]
    let face = [for (f in profile.delimiter_faces where f.family == piece.family) f][0]
    let g = lookup(face,face.facts,piece.codepoint);
    if (piece == null or g == null) error("math: bundled CMEX delimiter piece is unavailable")
    // Reverse makeFF's authored glyph translation to recover the original CMEX baseline.
    else {*:with_tex_metrics(g,piece.metrics), advance:piece.metrics.width + piece.metrics.italic,
        source_baseline:piece.shift}
}

pub fn tex_delimiter(profile, cp) any^ {
    let canonical = if (cp == 124) ord("∣") else if (cp == ord("‖")) ord("∥")
        else if (cp == 60) ord("⟨") else if (cp == 62) ord("⟩")
        else if (cp == ord("∖")) ord("\\") else cp
    let recipe = [for (r in profile.delimiter_data.recipes where r.codepoint == canonical) r][0]
    if (recipe == null) null
    else {
        let base = lookup({points:profile.delimiter_small_points},profile.delimiter_small_facts,canonical)
        let extension = recipe.chain[len(recipe.chain) - 1].metrics.extension
        let parts = [for (i,slot in extension)
            if (i < 3 and slot == 0) null else tex_piece(profile,slot)^];
        if (base == null and len(recipe.small) > 0) error("math: bundled small delimiter is unavailable")
        else {small:[for (m in recipe.small) {*:with_tex_metrics(base,m),advance:m.width + m.italic,
                source_baseline:recipe.small_shift}],
            variants:[for (v in recipe.chain where v.metrics.extension == null) tex_piece(profile,v.slot)^],
            top:parts[0], middle:parts[1], bottom:parts[2], repeat:parts[3]}
    }
}

pub fn tex_accent(profile, command) any^ {
    let entry = [for (a in profile.delimiter_data.accents where a.cmd == command) a][0];
    if (entry == null) null else {variants:[for (v in entry.chain) tex_piece(profile,v.slot)^],
        x_height:profile.delimiter_data.accent_x_height}
}

// CMSY10/7/5 and scaled CMR10 share these unchanged KaTeX_Main encodings.
pub fn tex_arrow_symbol(profile, ch, style) any^ {
    let entry = [for (s in profile.delimiter_data.arrow_symbols where s.codepoint == ord(ch)) s][0];
    if (entry == null) null else with_tex_metrics(
        lookup({points:profile.delimiter_small_points},profile.delimiter_small_facts,entry.codepoint),
        entry.metrics[if (style == "script") 1 else if (style == "scriptscript") 2 else 0])
}

fn style_facts(profile, style) => [for (entry in profile.style_faces where entry.style == style) entry.facts][0]

pub fn text_metrics(profile, style) => (style_facts(profile,style) or profile.facts).font_metrics

pub fn character(profile, ch, style, literal = false) map | error {
    let cp = if (literal) ord(ch) else variant(ch, style)
    let preferred = lookup(profile, profile.facts, cp)
    let actual = alphabet.effective_style(ch, style)
    let styled = style_facts(profile,actual)
    let ordinary = lookup(profile, styled or profile.facts, ord(ch))
    // D10.2.3 keeps TeX's boldsymbol face selection in the TeX profile.
    let bold = if (not profile.core and not literal and style == "bolditalic") bold_symbol(profile, ch) else null
    // Text punctuation must follow its text face, not the base math face's unchanged codepoint.
    if (bold != null) bold
    else if (literal and ordinary != null) ordinary
    else if (preferred != null) preferred
    else if (ordinary != null) ordinary
    else glyph(profile, ord(ch))^
}

// \boldsymbol sets a symbol from TeX's bold math version, whose symbol fonts (cmbx,
// cmbsy) are bold and upright: the bundled bold upright face's glyph, or null when
// it has none. Letters map to a math alphabet first and are not symbols here.
fn bold_symbol(profile, ch) any^ {
    let bold = style_facts(profile, "bold")
    if (bold == null or variant(ch, "bolditalic") != ord(ch)) null else lookup(profile, bold, ord(ch))
}

// a character \boldsymbol cannot embolden: its resolved glyph is not from a bold face
// (∇ maps to a bold italic alphabet member no bundled face has). It keeps the regular
// glyph, as amsbsy does without a bold font.
pub fn lacks_bold(profile, ch) any^ {
    let resolved = character(profile, ch, "bolditalic") or null;
    (resolved == null or (resolved.text_weight or 400) < 700)
}

// the characters inside \boldsymbol, symbol commands by their glyphs. Text is a string;
// a symbol is a tag name, which source_items yields for an element without a name.
pub fn bold_symbol_requests(node, inside = false) any^ {
    if (node is symbol) []
    else if (node is string) (if (not inside) [] else
        (let glyphs = sym.lookup_symbol(node),
         if (glyphs != null) split(glyphs, "") else if (slice(node, 0, 1) == "\\") [] else split(node, "")))
    else [for (child in ((source_items(node)) ^ { [] }), ch in ((bold_symbol_requests(child, inside or
        (node is element and name(node) == 'style_command' and string(node.cmd) == "\\boldsymbol"))) ^ { [] })) ch]
}

pub fn large_operator(profile, cp) map | error {
    let base = glyph(profile, cp)^
    let larger = lookup({points:profile.large_points}, profile.large_facts, cp);
    if (larger != null and larger.ink.bottom - larger.ink.top > base.ink.bottom - base.ink.top) larger else base
}

pub fn scale(profile, style) {
    if (profile.tex != null and profile.tex.scales[style] != null) profile.tex.scales[style]
    else if (style == "script") profile.facts.constants.script_percent_scale_down / 100.0
    else if (style == "scriptscript") profile.facts.constants.script_script_percent_scale_down / 100.0
    else 1.0
}
