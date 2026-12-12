// Static LaTeX package and class metadata shared by expansion and rendering (D10.2.2v2).
import meta: .adapter_metadata
import dingbats: .dingbats
import algorithmic: .algorithmic
import algorithm2e: .algorithm2e
import decorations: .decorations
import paragraph: .paragraph
import filler: .filler
import paralist: .paralist
import codeblocks: .codeblocks
import frames: .frames
import footmisc: .footmisc
import appendix: .appendix
import varioref: .varioref
import terms: .terms
import icons: .icons
import boxes: ~~.elements.boxes
import profiles: ~~.docclass.profiles

// `commands` names the commands and environments a package owns: they dispatch
// to its handlers and are attributed to it when unsupported, only while it is
// active. `conflicts` names packages that cannot be loaded with it.
// a face a font package requests: the family it replaces, the CSS stack of its
// installed look-alikes and the substitution message
fn face(name_str, role, css) => {face: name_str, role: role, css: css,
    message: name_str ++ " is not bundled; the CSS names it with installed look-alikes"}

// a math face: math keeps the bundled Computer Modern faces (Pkg_Math §3.2)
fn math_face(name_str) => {face: name_str, role: "math",
    message: name_str ++ " is not bundled; math keeps the bundled Computer Modern faces"}

let TIMES = face("Times", "main", "'TeX Gyre Termes','Times New Roman',Times,serif")
let TERMES = face("TeX Gyre Termes", "main", "'TeX Gyre Termes','Times New Roman',Times,serif")
let HELVETICA = face("Helvetica", "sans", "'TeX Gyre Heros',Helvetica,Arial,sans-serif")
let HEROS = face("TeX Gyre Heros", "sans", "'TeX Gyre Heros',Helvetica,Arial,sans-serif")
let COURIER = face("Courier", "mono", "'TeX Gyre Cursor','Courier New',Courier,monospace")
let PALATINO = face("Palatino", "main", "'TeX Gyre Pagella','Palatino Linotype',Palatino,'Book Antiqua',serif")
let PAGELLA = face("TeX Gyre Pagella", "main", "'TeX Gyre Pagella','Palatino Linotype',Palatino,'Book Antiqua',serif")

pub let CATALOG = {
    amsmath: {options: [], commands: ["DeclareMathOperator", "DeclareMathOperator*",
        "tag", "tag*", "numberwithin", "eqref"]},
    amssymb: {options: []},
    amsthm: {options: [], commands: ["theoremstyle", "newtheorem", "newtheorem*"]},
    bussproofs: {options: [], commands: ["prooftree"]},
    semantic: {options: ["inference", "tdiagram"]},
    IEEEtrantools: {options: ["retainorgcmds"]},
    graphicx: {options: [], commands: ["resizebox", "scalebox", "rotatebox", "reflectbox"]},
    hyperref: {options: ["colorlinks", "hidelinks", "linkcolor", "urlcolor", "citecolor", "pdfauthor", "pdftitle", "pdfsubject", "pdfkeywords", "pdfusetitle", "ocgcolorlinks", "bookmarks", "bookmarksnumbered"],
        commands: ["pdfbookmark", "hypersetup", "hypertarget", "hyperlink",
            "phantomsection", "texorpdfstring"]},
    cleveref: {options: [], commands: ["cref", "Cref"]},
    listings: {options: [], commands: ["lstset", "lstinline", "lstlisting"]},
    tcolorbox: {options: [], commands: ["tcolorbox"]},
    url: {options: []},
    geometry: {options: ["a4paper", "a5paper", "letterpaper", "legalpaper", "landscape", "portrait", "margin", "left", "right", "top", "bottom", "inner", "outer", "paperwidth", "paperheight"],
        commands: ["newgeometry", "restoregeometry"]},
    xcolor: {options: ["table", "svgnames", "dvipsnames", "usenames"], commands: ["colorlet"],
        option_implies: {table: ["colortbl"]}},
    booktabs: {options: []},
    array: {options: [], commands: ["newcolumntype"], preamble: ["newcolumntype"]},
    multirow: {options: []},
    makecell: {options: [], commands: ["makecell"]},
    cellspace: {options: []},
    caption: {options: meta.CAPTION_OPTIONS, commands: ["captionsetup", "captionof"]},
    subcaption: {options: meta.CAPTION_OPTIONS, commands: ["subfigure", "subtable"], implies: ["caption"]},
    slashbox: {options: [], commands: ["slashbox", "backslashbox"]},
    diagbox: {options: [], commands: ["diagbox"]},
    longtable: {options: []},
    tabularx: {options: [], implies: ["array"]},
    xltabular: {options: []},
    babel: {options: ["english", "german", "ngerman", "french", "spanish", "russian", "greek"],
        commands: ["selectlanguage", "foreignlanguage", "languageattribute", "spanishdecimal"]},
    polyglossia: {options: [], implies: ["fontspec"], commands: ["setdefaultlanguage", "setotherlanguage", "newfontfamily",
        "renewfontfamily", "XeTeXlinebreaklocale", "textenglish", "otherlanguage"]},
    vietnam: {options: ["utf8"]},
    multicol: {options: []},
    fontenc: {options: ["T1", "OT1", "T2A"]},
    inputenc: {options: ["utf8", "utf8x"]},
    lmodern: {options: []},
    // `font` requests a face Lambda does not ship: `role` says which family it
    // replaces, `css` the substitute stack, and a font-substitution diagnostic names it
    cmbright: {options: [], font: {face: "Computer Modern Bright", role: "main",
        css: "'Computer Modern Sans','Latin Modern Sans',sans-serif",
        message: "CM Bright is not bundled; using bundled Computer Modern Sans"}},
    helvet: {options: ["scaled"], font: {face: "Helvetica", role: "sans",
        css: "Helvetica,Arial,sans-serif",
        message: "Helvetica is not bundled; using a system sans-serif fallback"}},
    gfsporson: {options: [], commands: ["textporson"], font: {face: "GFS Porson", role: "greek",
        css: "'GFS Porson','Times New Roman',Georgia,serif",
        message: "GFS Porson is not bundled; using a Greek-capable serif fallback"}},
    eucal: {options: ["mathcal", "mathscr"], font: {face: "Euler calligraphic", role: "math",
        message: "Euler calligraphic is not bundled; using the math calligraphic font"}},
    mathrsfs: {options: [], font: {face: "Ralph Smith Formal Script", role: "math",
        message: "RSFS is not bundled; using the available math script font"}},
    cmap: {options: []},
    enumerate: {options: []},
    // fonts by name (fontspec.ls); polyglossia loads fontspec
    fontspec: {options: meta.FONTSPEC_OPTIONS, commands: meta.FONTSPEC_COMMANDS, preamble: meta.FONTSPEC_PREAMBLE},
    // the alphabet commands are the binding tex/binding/unicode-math.sty; math keeps the
    // bundled faces, so \setmathfont reports a substitution (fontspec.ls)
    'unicode-math': {options: ["math-style", "bold-style", "sans-style", "warnings-off", "trace"],
        commands: meta.FONTSPEC_MATH_COMMANDS, preamble: meta.FONTSPEC_MATH_PREAMBLE, implies: ["fontspec"]},
    // icons as Unicode look-alikes or their names (icons.ls)
    fontawesome5: {options: icons.OPTIONS, commands: icons.COMMANDS, command_prefix: icons.PREFIX,
        font: {face: "Font Awesome 5 Free", role: "symbol",
            message: "Font Awesome is not bundled; icons render as Unicode look-alikes or their names"}},
    // the text font packages: each face is asked for by name with installed
    // look-alikes, and reported as a substitution (§17.3: no faces are bundled)
    times: {options: [], font: [TIMES, HELVETICA, COURIER]},
    mathptmx: {options: [], font: [TIMES, math_face("Times math")]},
    newtxtext: {options: ["scaled", "osf", "lining", "tabular", "proportional", "sups", "defaultsups"],
        font: [TERMES, HEROS]},
    newtxmath: {options: ["libertine", "varvw", "vvarbb", "upint", "cmintegrals", "uprightGreek", "slantedGreek"],
        font: [math_face("New TX math")]},
    txfonts: {options: [], font: [TIMES, HELVETICA, COURIER, math_face("TX math")]},
    newpxtext: {options: ["scaled", "osf", "lining", "tabular", "proportional", "sups"], font: [PAGELLA]},
    newpxmath: {options: ["varvw", "vvarbb", "upint", "uprightGreek", "slantedGreek"],
        font: [math_face("New PX math")]},
    mathpazo: {options: ["sc", "osf", "slantedGreek"], font: [PALATINO, math_face("Palatino math")]},
    palatino: {options: [], font: [PALATINO, HELVETICA, COURIER]},
    libertine: {options: ["osf", "lining", "tabular", "proportional", "sb", "semibold", "scale", "scaled"],
        font: [face("Linux Libertine", "main", "'Linux Libertine O','Linux Libertine','Libertinus Serif',serif"),
            face("Linux Biolinum", "sans", "'Linux Biolinum O','Linux Biolinum','Libertinus Sans',sans-serif"),
            face("Linux Libertine Mono", "mono", "'Linux Libertine Mono O','Libertinus Mono',monospace")]},
    libertinus: {options: ["osf", "lining", "tabular", "proportional", "scale", "scaled", "type1", "otf"],
        font: [face("Libertinus Serif", "main", "'Libertinus Serif',serif"),
            face("Libertinus Sans", "sans", "'Libertinus Sans',sans-serif"),
            face("Libertinus Mono", "mono", "'Libertinus Mono',monospace"), math_face("Libertinus Math")]},
    charter: {options: [], font: [face("Charter", "main", "'Bitstream Charter',Charter,'XCharter',serif")]},
    kpfonts: {options: ["light", "oldstyle", "rmx", "sfmath", "veryoldstyle", "nomath"],
        font: [face("Kp Roman", "main", "'KpRoman','Kp Roman',serif"), face("Kp Sans", "sans", "'KpSans','Kp Sans',sans-serif"),
            face("Kp Mono", "mono", "'KpMono','Kp Mono',monospace"), math_face("Kp math")]},
    fourier: {options: ["upright", "sloped", "widespace", "expert", "oldstyle", "fulloldstyle"],
        font: [face("Utopia", "main", "Utopia,'Utopia Std','Erewhon',serif"), math_face("Fourier math")]},
    sourcesanspro: {options: ["default", "light", "semibold", "black", "extralight", "regular", "scale", "scaled"],
        font: [{*:face("Source Sans Pro", "sans", "'Source Sans Pro','Source Sans 3',sans-serif"), default_option: "default"}]},
    inconsolata: {options: ["scaled", "varqu", "varl", "zerostyle", "mono", "var0", "narrowiints"],
        font: [face("Inconsolata", "mono", "Inconsolata,monospace")]},
    beramono: {options: ["scaled"], font: [face("Bera Mono", "mono", "'Bera Sans Mono','Bitstream Vera Sans Mono','DejaVu Sans Mono',monospace")]},
    courier: {options: [], font: [COURIER]},
    psfrag: {options: [], commands: ["psfrag"]},
    ifthen: {options: [], commands: ["ifthenelse", "whiledo", "newboolean", "setboolean"]},
    cite: {options: []},
    preview: {options: ["graphics", "tightpage", "active"], commands: ["PreviewEnvironment"]},
    fancyhdr: {options: [], commands: ["lhead", "chead", "rhead", "lfoot", "cfoot", "rfoot", "fancyplain"]},
    lastpage: {options: []},
    csquotes: {options: ["autostyle"], commands: ["enquote"]},
    fullpage: {options: []},
    doi: {options: [], commands: ["doi"]},
    filecontents: {options: []},
    comment: {options: []},
    verbatim: {options: []},
    upquote: {options: []},
    // \NewDocumentCommand is native to the engine's kernel, as in current LaTeX
    xparse: {options: []},
    // declarations whose commands already render (textcomp symbols, \nameref,
    // EPS stays diagnosed with epstopdf); math symbol and alphabet packages
    textcomp: {options: []},
    gensymb: {options: []},
    nameref: {options: []},
    epstopdf: {options: []},
    amscd: {options: []},
    cancel: {options: []},
    latexsym: {options: []},
    stmaryrd: {options: []},
    esint: {options: []},
    upgreek: {options: []},
    bbm: {options: []},
    dsfont: {options: []},
    // bound on the engine (lmd/package/doc/latex/tex/binding/physics.sty): its commands
    // expand into math before the digester runs
    physics: {options: ["arrowdel", "italicdiff", "notrig"], implies: ["amsmath"],
        conflicts: [{package: "siunitx", message: "physics and siunitx both define \\qty"}]},
    // a binding for the macro layer (\DeclarePairedDelimiter, \prescript, ...); colon
    // relations and environments are math, tag forms are owned here
    mathtools: {options: ["fixamsmath", "donotfixamsmathbugs", "allowspaces", "disallowspaces",
        "legacycolonsymbols", "centercolon"], implies: ["amsmath"],
        commands: ["newtagform", "renewtagform", "usetagform", "mathtoolsset"],
        preamble: ["newtagform", "renewtagform", "usetagform"]},
    bm: {options: []},
    // \xspace is the engine binding (binding/xspace.sty)
    xspace: {options: []},
    // text decorations (decorations.ls); soul's settings hold until changed
    soul: {options: [], commands: decorations.SOUL_COMMANDS ++ decorations.SOUL_SETTINGS,
        preamble: decorations.SOUL_SETTINGS},
    // paragraph packages (paragraph.ls): declarations act like \centering
    setspace: {options: paragraph.SETSPACE_OPTIONS,
        commands: paragraph.SETSPACE_DECLARATIONS ++ paragraph.SETSPACE_ENVIRONMENTS,
        preamble: paragraph.SETSPACE_DECLARATIONS},
    parskip: {options: ["skip", "indent", "parfill"]},
    // filler paragraphs from bundled public-domain text (filler.ls)
    lipsum: {options: ["nopar"], commands: filler.COMMANDS.lipsum},
    // code blocks through the listings renderer; \VerbatimInput and \inputminted read
    // files and are reported, as is \VerbatimInput's highlighting cousin \inputminted
    fancyvrb: {options: [], commands: codeblocks.FANCYVRB_ENVIRONMENTS ++ ["Verb", "fvset", "VerbatimInput"],
        preamble: ["fvset"]},
    minted: {options: ["newfloat", "outputdir", "cache", "finalizecache", "frozencache"],
        commands: ["minted", "mint", "mintinline", "setminted", "inputminted", "listoflistings"],
        preamble: ["setminted"]},
    fancybox: {options: [], commands: boxes.FANCYBOX_COMMANDS},
    boxedminipage: {options: [], commands: ["boxedminipage"]},
    // framed blocks on the frame-box model (frames.ls)
    framed: {options: [], commands: frames.FRAMED},
    mdframed: {options: ["framemethod", "xcolor"], commands: ["mdframed", "newmdenv", "mdfdefinestyle",
        "surroundwithmdframed", "mdfsetup"], preamble: ["newmdenv", "mdfdefinestyle"]},
    // compact, run-in and inline lists, and enumerate's label templates
    paralist: {options: ["newitem", "olditem", "newenum", "oldenum", "alwaysadjust", "neveradjust", "neverdecrease", "increaseonly", "defblank", "pointlessenum", "pointedenum", "flushleft"],
        commands: paralist.ENVIRONMENT_NAMES},
    blindtext: {options: ["english", "math"], commands: filler.COMMANDS.blindtext},
    ragged2e: {options: [], commands: paragraph.RAGGED_DECLARATIONS ++ paragraph.RAGGED_ENVIRONMENT_NAMES},
    // without normalem, ulem underlines \emph
    ulem: {options: ["normalem", "normalbf", "UWforbf"], commands: decorations.ULEM_COMMANDS ++
        ["emph", "normalem", "ULforem"], preamble: ["normalem", "ULforem"]},
    // symbol marks, the footnote rule and \footref (footmisc.ls)
    footmisc: {options: footmisc.OPTIONS, commands: ["footref"]},
    // table colors and rule colors in the table builder (array.ls, render.ls)
    colortbl: {options: [], commands: ["rowcolor", "cellcolor", "columncolor", "arrayrulecolor",
        "doublerulesepcolor"], implies: ["array"], preamble: ["arrayrulecolor", "doublerulesepcolor"]},
    hhline: {options: [], commands: ["hhline"]},
    // D columns on the siunitx decimal grid (array.ls)
    dcolumn: {options: [], implies: ["array"]},
    // a caption and notes held to the table's width (render.ls)
    threeparttable: {options: ["para", "flushleft", "online", "normal"],
        commands: ["threeparttable", "tablenotes", "tnote", "measuredfigure"]},
    // keys on graphicx's sizing and the frame-box model (adjustbox.ls)
    adjustbox: {options: ["export", "Export"], commands: ["adjustbox"], implies: ["graphicx"]},
    // heading formats, spacing and fonts (titles.ls)
    titlesec: {options: meta.TITLESEC_OPTIONS, commands: meta.TITLESEC_COMMANDS,
        preamble: meta.TITLESEC_COMMANDS},
    sectsty: {options: [], commands: meta.SECTSTY_COMMANDS, preamble: meta.SECTSTY_COMMANDS},
    // contents styling through the engine binding tex/binding/tocloft.sty (contents.ls)
    tocloft: {options: meta.TOCLOFT_OPTIONS, commands: meta.TOCLOFT_COMMANDS,
        preamble: meta.TOCLOFT_COMMANDS},
    // the title block: titling's code and hooks, authblk's authors (frontmatter.ls);
    // tex/binding/{titling,authblk}.sty declare the macros documents redefine
    titling: {options: meta.TITLING_OPTIONS, commands: meta.TITLING_COMMANDS,
        preamble: slice(meta.TITLING_COMMANDS, 0, 6)},
    authblk: {options: meta.AUTHBLK_OPTIONS, commands: meta.AUTHBLK_COMMANDS,
        preamble: meta.AUTHBLK_COMMANDS},
    // the term registry (terms.ls); tex/binding/{glossaries,nomencl,acronym}.sty declare
    // the macros documents rename, and \loadglsentries reads through \input
    glossaries: {options: terms.GLOSSARIES_OPTIONS, commands: terms.GLOSSARIES_COMMANDS,
        preamble: terms.GLOSSARIES_PREAMBLE},
    acronym: {options: terms.ACRONYM_OPTIONS, commands: terms.ACRONYM_COMMANDS, preamble: ["acrodef", "acrodefplural"]},
    nomencl: {options: terms.NOMENCL_OPTIONS, commands: terms.NOMENCL_COMMANDS, preamble: ["makenomenclature"]},
    makeidx: {options: [], commands: ["makeindex", "printindex", "index"], preamble: ["makeindex"]},
    imakeidx: {options: terms.IMAKEIDX_OPTIONS, commands: terms.INDEX_COMMANDS, preamble: ["makeindex", "indexsetup"]},
    // references with English page phrases (varioref.ls)
    varioref: {options: varioref.OPTIONS, commands: varioref.COMMANDS},
    // per-chapter contents; tex/binding/minitoc.sty declares the title macros
    minitoc: {options: meta.MINITOC_OPTIONS, commands: meta.MINITOC_COMMANDS,
        preamble: ["dominitoc", "dosecttoc", "doparttoc", "mtcsettitle"]},
    // CSV tables through the engine binding tex/binding/csvsimple.sty; l3 and legacy
    // choose csvsimple's implementation, and the binding is both
    csvsimple: {options: ["l3", "legacy"]},
    // PDF pages through graphicx's PDF path (pdfpages.ls)
    pdfpages: {options: ["final", "draft"], commands: ["includepdf", "includepdfset"],
        implies: ["graphicx"], preamble: ["includepdfset"]},
    // lettered appendices on \appendix's counters (appendix.ls)
    appendix: {options: appendix.OPTIONS, commands: appendix.COMMANDS},
    // slanted fractions, in math or text
    nicefrac: {options: ["nice", "ugly"], commands: ["nicefrac"]},
    xfrac: {options: [], commands: ["sfrac"]},
    // \ce and \pu through lambda.doc.math's bounded mhchem profile, in math or text
    mhchem: {options: ["version"], commands: ["ce", "pu"]},
    // `preamble` lists owned commands that belong in the preamble, so they are not
    // reported there as unsupported
    float: {options: [], commands: ["newfloat", "floatname", "floatstyle", "restylefloat",
        "listof", "floatplacement"],
        preamble: ["newfloat", "floatname", "floatstyle", "restylefloat", "floatplacement"]},
    // the algorithm float (floats.kinds_for); its style and numbering follow these options
    algorithm: {options: ["plain", "ruled", "boxed", "section", "chapter", "H"],
        commands: ["listofalgorithms"], implies: ["float"],
        conflicts: [{package: "algorithm2e", message: "algorithm and algorithm2e both define the algorithm float"}]},
    algorithm2e: {options: ["ruled", "boxed", "boxruled", "plain", "linesnumbered", "lined", "vlined",
        "noline", "noend", "longend", "shortend", "english"],
        commands: ["listofalgorithms"] ++ algorithm2e.COMMANDS,
        preamble: algorithm2e.SETTINGS ++ ["SetKwFunction", "SetKwProg", "SetKw", "SetKwData", "ResetInOut"]},
    // subfig's \subfloat[caption]{body} and subfigure's \subfigure[caption]{body}
    subfig: {options: [], commands: ["subfloat"],
        conflicts: [{package: "subcaption", message: "subfig and subcaption define the same subfloats"},
                    {package: "subfigure", message: "subfig replaces the obsolete subfigure package"}]},
    subfigure: {options: [], commands: ["subfigure"],
        conflicts: [{package: "subcaption", message: "subfigure and subcaption both define subfigure"}]},
    wrapfig: {options: [], commands: ["wrapfigure", "wraptable"]},
    rotating: {options: [], commands: ["sidewaysfigure", "sidewaystable", "turn", "rotate", "sideways"]},
    pdflscape: {options: [], commands: ["landscape"]},
    lscape: {options: [], commands: ["landscape"]},
    algpseudocode: {options: ["noend"], commands: ["algorithmic"] ++ algorithmic.PSEUDOCODE_COMMANDS,
        preamble: ["algrenewcommand", "algnewcommand"] ++ algorithmic.LABEL_MACROS},
    algorithmic: {options: [], commands: ["algorithmic"] ++ algorithmic.ALGORITHMIC_COMMANDS},
    // continuous output never moves floats, so a barrier and its options change nothing
    placeins: {options: ["section", "above", "below"], commands: ["FloatBarrier"]},
    indentfirst: {options: []},
    bookmark: {options: [], commands: ["bookmark"], implies: ["hyperref"]},
    pifont: {options: [], commands: ["ding", "dinglist", "dingautolist", "dingline", "dingfill"]},
    marvosym: {options: [], commands: [for (k, v at dingbats.MARVOSYM) string(k)]},
    todonotes: {options: ["colorinlistoftodos"]},
    biblatex: {options: ["style", "citestyle", "bibstyle", "sorting",
        "maxnames", "minnames", "maxcitenames", "mincitenames",
        "maxbibnames", "minbibnames", "giveninits", "uniquename",
        "doi", "url", "isbn", "natbib", "backref", "backend"],
        commands: meta.BIB_CITATIONS ++ ["nocite", "printbibliography", "addbibresource"]},
    // loads biblatex with its Chicago styles; formatted through CSL (Lambda_Design_BibTeX_CSL §7.4)
    'biblatex-chicago': {options: ["authordate", "notes", "backend"]},
    natbib: {options: ["numbers", "authoryear", "round", "square", "sort&compress"],
        conflicts: [{package: "biblatex", code: "conflicting-bibliography-packages",
            message: "Load biblatex with its natbib option instead of loading both packages"}]},
    enumitem: {options: [], commands: ["setlist"]},
    microtype: {options: ["kerning", "tracking", "spacing", "protrusion", "expansion"]},
    siunitx: {options: [], commands: ["sisetup", "ang", "num", "si", "unit", "SI", "qty"]},
    tikz: {options: [], commands: ["usetikzlibrary", "tikzset", "pgfkeys", "pgfmathsetmacro",
        "pgfmathdeclarefunction"]},
    tikzpeople: {options: ["demo"], commands: ["alltikzpeople", "alltikzpeople*"]},
    pgfplots: {options: []}
}

// Class profiles (Lambda_Impl_Latex_Packages §14); a beside-document .cls of another
// name runs on the engine. `base` numbers headings as article, report or book does,
// unless `numbering` names another scheme; `options`, `commands` and `preamble` follow
// the CATALOG shape, and the classes of a `family` share its handler-table entry.
// `implies` names the packages a class loads; `theorems` the environments it defines.
let KOMA = {family: "koma", options: profiles.KOMA_OPTIONS, commands: profiles.KOMA_COMMANDS,
    preamble: profiles.KOMA_FIELDS ++ profiles.KOMA_SETTINGS, option_implies: {parskip: ["parskip"]}}
let AMS = {family: "ams", options: profiles.AMS_OPTIONS, commands: profiles.AMS_COMMANDS,
    preamble: profiles.AMS_COMMANDS, implies: ["amsmath", "amsthm"]}
let REVTEX = {base: "article", family: "revtex", options: profiles.REVTEX_OPTIONS,
    commands: profiles.REVTEX_COMMANDS, preamble: profiles.REVTEX_COMMANDS, implies: ["natbib"]}

pub let CLASSES = {
    article: {base: "article", options: profiles.STANDARD_OPTIONS},
    report: {base: "report", options: profiles.CHAPTER_OPTIONS},
    book: {base: "book", options: profiles.CHAPTER_OPTIONS},
    standalone: {base: "article", options: profiles.STANDALONE_OPTIONS},
    // tier A: aliases with small command sets
    extarticle: {base: "article", options: profiles.EXT_OPTIONS},
    extreport: {base: "report", options: profiles.EXT_OPTIONS ++ ["openright", "openany"]},
    extbook: {base: "book", options: profiles.EXT_OPTIONS ++ ["openright", "openany"]},
    scrartcl: {base: "article", *:KOMA},
    scrreprt: {base: "report", *:KOMA},
    scrbook: {base: "book", *:KOMA},
    amsart: {base: "article", *:AMS},
    amsproc: {base: "article", *:AMS},
    amsbook: {base: "book", *:AMS},
    memoir: {base: "book", options: profiles.MEMOIR_OPTIONS, commands: profiles.MEMOIR_COMMANDS,
        preamble: profiles.MEMOIR_SETTINGS},
    // tier B: journal classes
    IEEEtran: {base: "article", numbering: "ieee", options: profiles.IEEE_OPTIONS,
        commands: profiles.IEEE_COMMANDS, preamble: profiles.IEEE_PREAMBLE},
    llncs: {base: "article", options: profiles.LLNCS_OPTIONS, commands: profiles.LLNCS_COMMANDS,
        preamble: profiles.LLNCS_COMMANDS, theorems: profiles.LLNCS_THEOREMS},
    elsarticle: {base: "article", options: profiles.ELSARTICLE_OPTIONS, commands: profiles.ELSARTICLE_COMMANDS,
        preamble: profiles.ELSARTICLE_PREAMBLE, implies: ["natbib", "graphicx"]},
    'revtex4-2': REVTEX,
    'revtex4-1': REVTEX,
    acmart: {base: "article", options: profiles.ACMART_OPTIONS, commands: profiles.ACMART_COMMANDS,
        preamble: profiles.ACMART_PREAMBLE,
        implies: ["amsmath", "natbib", "hyperref", "graphicx", "xcolor", "booktabs"], theorems: profiles.ACMART_THEOREMS},
    // tier C: classes with their own document model
    letter: {base: "article", options: profiles.LETTER_OPTIONS, commands: profiles.LETTER_COMMANDS,
        preamble: profiles.LETTER_FIELDS ++ ["makelabels"]},
    exam: {base: "article", options: profiles.EXAM_OPTIONS, commands: profiles.EXAM_COMMANDS,
        preamble: profiles.EXAM_SETTINGS}
}

// names the TeX engine leaves to the script adapters (Lambda_Design_TeX_Engine §5)
pub fn adapter_names() => [for (k, v in CATALOG) string(k)] ++ [for (k, v in CLASSES) string(k)] ++
    ["pgf", "amsfonts", "color"]

// the classes whose kernel defines \chapter (the engine declares it for them)
pub fn chaptered_classes() => [for (k, v in CLASSES where v.base != "article") string(k)]
