"""The sole hand-maintained predefined-name catalog.

The pool number is encoded in the upper 16 bits of NameId; ordinals begin at
one.  Later pools may alias an owning spelling rather than create a second
STRING identity.
"""

MARKUP_TAGS = """
A ABBR ACRONYM ADDRESS ALTGLYPH ALTGLYPHDEF ALTGLYPHITEM ANIMATECOLOR
ANIMATEMOTION ANIMATETRANSFORM ANNOTATION_XML APPLET AREA ARTICLE ASIDE AUDIO
B BASE BASEFONT BDI BDO BGSOUND BIG BLINK BLOCKQUOTE BODY BR BUTTON CANVAS
CAPTION CENTER CITE CLIPPATH CODE COL COLGROUP DATA DATALIST DD DEL DESC DETAILS
DFN DIALOG DIR DIV DL DT EM EMBED FEBLEND FECOLORMATRIX FECOMPONENTTRANSFER
FECOMPOSITE FECONVOLVEMATRIX FEDIFFUSELIGHTING FEDISPLACEMENTMAP FEDISTANTLIGHT
FEDROPSHADOW FEFLOOD FEFUNCA FEFUNCB FEFUNCG FEFUNCR FEGAUSSIANBLUR FEIMAGE
FEMERGE FEMERGENODE FEMORPHOLOGY FEOFFSET FEPOINTLIGHT FESPECULARLIGHTING
FESPOTLIGHT FETILE FETURBULENCE FIELDSET FIGCAPTION FIGURE FONT FOOTER
FOREIGNOBJECT FORM FRAME FRAMESET GLYPHREF H1 H2 H3 H4 H5 H6 HEAD HEADER HGROUP
HR HTML I IFRAME IMAGE IMG INPUT INS ISINDEX KBD KEYGEN LABEL LEGEND LI
LINEARGRADIENT LINK LISTING MAIN MALIGNMARK MAP MARK MARQUEE MATH MENU META
METER MFENCED MGLYPH MI MN MO MS MTEXT MULTICOL NAV NEXTID NOBR NOEMBED NOFRAMES
NOSCRIPT OBJECT OL OPTGROUP OPTION OUTPUT P PARAM PATH PICTURE PLAINTEXT PRE
PROGRESS Q RADIALGRADIENT RB RP RT RTC RUBY S SAMP SCRIPT SECTION SELECT SLOT
SMALL SOURCE SPACER SPAN STRIKE STRONG STYLE SUB SUMMARY SUP SVG TABLE TBODY TD
TEMPLATE TEXTAREA TEXTPATH TFOOT TH THEAD TIME TITLE TR TRACK TT U UL VAR VIDEO
WBR WEBVIEW XMP
""".split()

# This is the only spelling authority for generated markup tag identities. The
# original HTML table was a second authority and allowed native code to assign
# a different identity to a generated spelling.
MARKUP_TAG_ENTRIES = [(tag, tag.lower().replace("_", "-")) for tag in MARKUP_TAGS]
MARKUP_EXTRA_ENTRIES = [
    ("CLASS", "class"), ("ID", "id"), ("HREF", "href"), ("SRC", "src"),
    ("WIDTH", "width"), ("HEIGHT", "height"), ("DISPLAY", "display"),
    ("COLOR", "color"), ("BACKGROUND", "background"), ("OPEN", "open"),
    ("CONTROLS", "controls"),
]
# append new identities after the existing catalog tail (D5.6.1).
MARKUP_TRAILING_ENTRIES = [
    ("SCENE3D", "scene"), ("GEOMAP", "geomap"),
    ("CSS_WEBKIT_BOX_ORIENT", "-webkit-box-orient"),
    ("CSS_HYPHENATE_LIMIT_CHARS", "hyphenate-limit-chars"),
    ("CSS_PAGE", "page"), ("CSS_STRING_SET", "string-set"),
    ("CSS_FOOTNOTE_POLICY", "footnote-policy"),
    ("CSS_X", "x"),
    ("CSS_Y", "y"),
    ("CSS_CX", "cx"),
    ("CSS_CY", "cy"),
    ("CSS_R", "r"),
    ("CSS_RX", "rx"),
    ("CSS_RY", "ry"),
    ("CSS_SHAPE_OUTSIDE", "shape-outside"),
    ("CSS_SHAPE_MARGIN", "shape-margin"),
    ("CSS_SHAPE_IMAGE_THRESHOLD", "shape-image-threshold"),
    ("CSS_ANCHOR_NAME", "anchor-name"),
    ("CSS_ANCHOR_SCOPE", "anchor-scope"),
    ("CSS_POSITION_ANCHOR", "position-anchor"),
    ("CSS_POSITION_AREA", "position-area"),
    ("CSS_COLOR_SCHEME", "color-scheme"),
    # Internal nodes use catalog names even when they have no document pool.
    ("DOM_DOCUMENT", "#document"),
    ("DOM_DOCUMENT_FRAGMENT", "#document-fragment"),
    ("DOM_ANONYMOUS_TEXT_ITEM", "anonymous-text-item"),
    ("DOM_ANON_TABLE", "::anon-table"),
    ("DOM_ANON_TBODY", "::anon-tbody"),
    ("DOM_ANON_TR", "::anon-tr"),
    ("DOM_ANON_TD", "::anon-td"),
    ("DOM_FIRST_LETTER", "::first-letter"),
    ("DOM_BEFORE", "::before"),
    ("DOM_AFTER", "::after"),
    ("DOM_MARKER", "::marker"),
    ("DOM_BACKDROP", "::backdrop"),
    ("DOM_GENERATED", "::generated"),
    ("DOM_LEADER", "::leader"),
    ("DOM_MARGIN", "::margin"),
    ("CSS_MASK", "mask"),
    ("CSS_MASK_POSITION", "mask-position"),
    ("CSS_MASK_SIZE", "mask-size"),
    ("CSS_MASK_REPEAT", "mask-repeat"),
    ("CSS_MASK_ORIGIN", "mask-origin"),
    ("CSS_MASK_CLIP", "mask-clip"),
    ("CSS_MASK_MODE", "mask-mode"),
    ("CSS_MASK_COMPOSITE", "mask-composite"),
    ("CSS_RUBY_OVERHANG", "ruby-overhang"),
    ("CSS_RUBY_MERGE", "ruby-merge"),
    ("CSS_VIEW_TIMELINE", "view-timeline"),
    ("CSS_VIEW_TIMELINE_NAME", "view-timeline-name"),
    ("CSS_VIEW_TIMELINE_AXIS", "view-timeline-axis"),
    ("CSS_VIEW_TIMELINE_INSET", "view-timeline-inset"),
    ("CSS_ANIMATION_TIMELINE", "animation-timeline"),
    ("CSS_ANIMATION_RANGE", "animation-range"),
    ("CSS_ANIMATION_RANGE_START", "animation-range-start"),
    ("CSS_ANIMATION_RANGE_END", "animation-range-end"),
    ("CSS_WHITE_SPACE_COLLAPSE", "white-space-collapse"),
]
MARKUP_ENTRY_SYMBOLS = {
    spelling: symbol for symbol, spelling in MARKUP_TAG_ENTRIES + MARKUP_EXTRA_ENTRIES + MARKUP_TRAILING_ENTRIES
}

# CSS dispatch codes are deliberately defined by css_properties.cpp.  This list
# owns their byte spelling for generated NameId lookup; shared markup spellings
# remain owned by the earlier markup records below.
CSS_PROPERTY_SPELLINGS = """
display width height color background font position top right bottom left z-index float clear overflow overflow-x overflow-y
visibility clip clip-path direction unicode-bidi writing-mode min-width min-height
max-width max-height margin-top margin-right margin-bottom margin-left margin-block
margin-block-start margin-block-end margin-inline margin-inline-start margin-inline-end
margin-trim padding-top padding-right padding-bottom padding-left padding-block
padding-block-start padding-block-end padding-inline padding-inline-start padding-inline-end
border-top-width border-right-width border-bottom-width border-left-width border-top-style
border-right-style border-bottom-style border-left-style border-top-color border-right-color
border-bottom-color border-left-color border-width border-style border-color border-top
border-right border-bottom border-left border-inline border-inline-width border-inline-style
border-inline-color border-inline-start border-inline-start-width border-inline-start-style
border-inline-start-color border-inline-end border-inline-end-width border-inline-end-style
border-inline-end-color border-block border-block-style border-block-start
border-block-start-style border-block-end border-block-end-style border-block-width border-block-color
border-block-start-width border-block-start-color border-block-end-color border-block-end-width
border-start-start-radius border-start-end-radius border-end-start-radius border-end-end-radius
box-sizing box-decoration-break aspect-ratio fill stroke stroke-width font-family font-size
font-weight font-style font-variant font-size-adjust font-kerning font-variant-ligatures
font-variant-caps font-variant-numeric font-variant-alternates font-variant-east-asian
font-feature-settings font-language-override font-optical-sizing font-variation-settings
font-display letter-spacing word-spacing text-shadow line-height text-align text-decoration
text-transform initial-letter text-wrap-style text-spacing-trim text-autospace white-space vertical-align
background-color background-image background-repeat background-position background-size
flex-direction flex-wrap flex-flow justify-content align-items align-content place-content align-self
flex-grow flex-shrink flex-basis order grid-template-columns grid-template-rows
grid-column-start grid-column-end grid-row-start grid-row-end grid-column-gap grid-row-gap
justify-items justify-self place-items place-self grid-template grid-template-areas grid-auto-rows
grid-auto-columns grid-auto-flow grid-row grid-column grid-area grid-gap opacity cursor
border-radius border-top-left-radius border-top-right-radius border-bottom-right-radius
border-bottom-left-radius background-attachment background-origin background-clip
background-position-x background-position-y background-blend-mode filter backdrop-filter
transform transform-origin transform-style backface-visibility perspective perspective-origin
animation animation-name animation-duration animation-timing-function animation-delay
animation-iteration-count animation-direction animation-fill-mode animation-play-state transition
margin padding border flex grid column-width column-count columns column-rule column-rule-width
column-rule-style column-rule-color column-span column-fill column-height column-wrap gap row-gap
column-gap block-size inline-size min-block-size min-inline-size max-block-size max-inline-size
inset inset-block inset-block-start inset-block-end inset-inline inset-inline-start inset-inline-end
text-decoration-line text-decoration-style text-decoration-color text-decoration-thickness
text-emphasis text-emphasis-style text-emphasis-color text-emphasis-position text-overflow word-break
line-break hyphens hyphenate-character hyphenate-limit-chars overflow-wrap word-wrap tab-size hanging-punctuation text-justify text-align-all
text-align-last list-style list-style-type list-style-position list-style-image counter-reset
counter-increment counter-set content quotes font-stretch text-orientation text-combine-upright
text-indent border-collapse border-spacing caption-side empty-cells table-layout resize accent-color
caret-color caret-shape nav-index nav-up nav-right nav-down nav-left appearance field-sizing user-select
box-shadow border-image border-image-source border-image-slice border-image-width border-image-outset
border-image-repeat outline outline-style outline-width outline-color outline-offset break-before
break-after break-inside page-break-before page-break-after page-break-inside orphans widows container
container-type container-name contain contain-intrinsic-width contain-intrinsic-height
contain-intrinsic-size alignment-baseline baseline-shift baseline-source dominant-baseline text-box
text-box-trim text-box-edge isolation mix-blend-mode object-fit object-position object-view-box
pointer-events float-defer float-offset float-reference image-orientation image-rendering marker-offset
mask-image mask-type nesting overflow-block overflow-clip-margin overflow-inline overscroll-behavior
ruby-align ruby-position scroll-behavior scroll-margin scroll-padding scroll-snap-align
scroll-snap-type transition-delay transition-duration transition-property transition-timing-function
wrap-flow wrap-through line-clamp -webkit-line-clamp contain-intrinsic-inline-size contain-intrinsic-block-size scrollbar-gutter content-visibility all zoom text-wrap text-wrap-mode text-underline-offset text-decoration-skip-ink text-underline-position overscroll-behavior-x overscroll-behavior-y
scroll-margin-top scroll-margin-right scroll-margin-bottom scroll-margin-left scroll-margin-block scroll-margin-block-start scroll-margin-block-end scroll-margin-inline scroll-margin-inline-start scroll-margin-inline-end
scroll-padding-top scroll-padding-right scroll-padding-bottom scroll-padding-left scroll-padding-block scroll-padding-block-start scroll-padding-block-end scroll-padding-inline scroll-padding-inline-start scroll-padding-inline-end
translate rotate scale
fill-opacity stroke-opacity stroke-dasharray stroke-dashoffset stroke-linecap stroke-linejoin stroke-miterlimit fill-rule clip-rule paint-order stop-color stop-opacity flood-color flood-opacity lighting-color
marker-start marker-mid marker-end marker vector-effect color-interpolation color-interpolation-filters text-anchor
-webkit-box-orient
page string-set footnote-policy
x y cx cy r rx ry
shape-outside shape-margin shape-image-threshold
anchor-name anchor-scope position-anchor position-area color-scheme
mask mask-position mask-size mask-repeat mask-origin mask-clip mask-mode mask-composite
ruby-overhang ruby-merge view-timeline view-timeline-name view-timeline-axis view-timeline-inset
animation-timeline animation-range animation-range-start animation-range-end
white-space-collapse
""".split()

CSS_PROPERTY_ENTRIES = [
    ("CSS_" + spelling.lstrip("-").upper().replace("-", "_").replace("*", "STAR"), spelling)
    for spelling in CSS_PROPERTY_SPELLINGS
    if spelling not in MARKUP_ENTRY_SYMBOLS  # markup owns shared spellings.
]

POOLS = {
    0: ("markup", MARKUP_TAG_ENTRIES + MARKUP_EXTRA_ENTRIES + CSS_PROPERTY_ENTRIES + MARKUP_TRAILING_ENTRIES),
    1: ("lambda", [
        ("TYPE", "type"), ("STRING", "string"), ("NUMBER", "number"),
        ("BOOLEAN", "boolean"), ("LENGTH", "length"),
    ]),
    2: ("js", [
        ("CONSTRUCTOR", "constructor"), ("PROTOTYPE", "prototype"),
        ("NAME", "name"), ("TO_STRING", "toString"), ("VALUE_OF", "valueOf"),
        ("ITERATOR", "Symbol.iterator", "SYMBOL"),
        ("TO_PRIMITIVE", "Symbol.toPrimitive", "SYMBOL"),
        ("HAS_INSTANCE", "Symbol.hasInstance", "SYMBOL"),
        ("TO_STRING_TAG", "Symbol.toStringTag", "SYMBOL"),
        ("ASYNC_ITERATOR", "Symbol.asyncIterator", "SYMBOL"),
        ("SPECIES", "Symbol.species", "SYMBOL"), ("MATCH", "Symbol.match", "SYMBOL"),
        ("REPLACE", "Symbol.replace", "SYMBOL"), ("SEARCH", "Symbol.search", "SYMBOL"),
        ("SPLIT", "Symbol.split", "SYMBOL"), ("UNSCOPABLES", "Symbol.unscopables", "SYMBOL"),
        ("IS_CONCAT_SPREADABLE", "Symbol.isConcatSpreadable", "SYMBOL"),
        ("MATCH_ALL", "Symbol.matchAll", "SYMBOL"),
        ("ASYNC_DISPOSE", "Symbol.asyncDispose", "SYMBOL"),
        ("DISPOSE", "Symbol.dispose", "SYMBOL"),
    ]),
}
