// Package declarations used by expansion without importing rendering handlers (D10.2.2v2).

// bib_model
pub let BIB_CITATIONS = ["cite", "parencite", "textcite", "autocite", "footcite",
    "citeauthor", "citetitle", "citeyear", "fullcite", "cites", "parencites",
    "textcites", "autocites", "citet", "citep"]

// caption
pub let CAPTION_OPTIONS = ["font", "labelfont", "textfont", "labelsep", "justification", "skip", "labelformat"]

// frontmatter
pub let TITLING_COMMANDS = ["pretitle", "posttitle", "preauthor", "postauthor", "predate", "postdate",
    "thetitle", "theauthor", "thedate"]
pub let TITLING_OPTIONS = ["titlepage", "notitlepage", "pagestyles", "placement"]
pub let AUTHBLK_COMMANDS = ["author", "affil"]
pub let AUTHBLK_OPTIONS = ["auth-sc", "auth-sc-lg", "auth-lg", "affil-sl", "affil-it", "noblocks", "blocks"]

// contents
pub let TOCLOFT_COMMANDS = ["cftsetindents", "cftsetpnumwidth", "cftsetrmarg", "cftpagenumbersoff",
    "cftpagenumberson", "newlistof"]
pub let TOCLOFT_OPTIONS = ["titles", "subfigure", "subfig", "float", "memoir", "rmarg",
    "tocloftpagestyle", "notoc", "notocbasic", "nolof", "nolot", "nofloats", "fixtitles"]
pub let MINITOC_COMMANDS = ["dominitoc", "minitoc", "dosecttoc", "secttoc", "doparttoc", "parttoc",
    "faketableofcontents", "mtcaddchapter", "mtcaddsection", "mtcaddpart", "mtcsettitle", "adjustmtc",
    "adjuststc", "adjustptc"]
pub let MINITOC_OPTIONS = ["tight", "k-tight", "loose", "k-loose", "insection", "notoc", "notlof", "notlot",
    "notoccc", "hints", "nohints", "undotted", "dotted", "delayprint", "listfiles", "nolistfiles",
    "checkfiles", "nocheckfiles", "english", "vietnam", "french", "german", "spanish", "italian",
    "russian", "greek"]

// fontspec
pub let FONTSPEC_COMMANDS = ["setmainfont", "setsansfont", "setmonofont", "newfontfamily", "renewfontfamily",
    "setfontfamily", "newfontface", "renewfontface", "fontspec", "addfontfeatures", "addfontfeature",
    "defaultfontfeatures"]
pub let FONTSPEC_PREAMBLE = ["setmainfont", "setsansfont", "setmonofont", "newfontfamily", "renewfontfamily",
    "setfontfamily", "newfontface", "renewfontface", "defaultfontfeatures"]
pub let FONTSPEC_OPTIONS = ["no-math", "no-config", "quiet", "silent", "math", "config"]
pub let FONTSPEC_MATH_COMMANDS = ["setmathfont", "setmathfontface", "unimathsetup", "setoperatorfont"]
pub let FONTSPEC_MATH_PREAMBLE = FONTSPEC_MATH_COMMANDS

// titles
pub let TITLESEC_COMMANDS = ["titleformat", "titlespacing", "titlelabel"]
pub let TITLESEC_OPTIONS = ["rm", "sf", "tt", "md", "bf", "up", "it", "sl", "sc", "big", "medium",
    "small", "tiny", "raggedleft", "center", "raggedright", "compact", "explicit", "pagestyles",
    "clearempty", "toctitles", "newparttoc", "oldparttoc", "rigidchapters", "rubberchapters",
    "bottomtitles", "nobottomtitles", "nobottomtitles*", "indentafter", "noindentafter", "calcwidth",
    "nostruts", "aftersep", "largestsep", "loadonly"]
pub let SECTSTY_FONTS = {partfont: ["part"], chapterfont: ["chapter"], sectionfont: ["section"],
    subsectionfont: ["subsection"], subsubsectionfont: ["subsubsection"], paragraphfont: ["paragraph"],
    subparagraphfont: ["subparagraph"], minisecfont: ["minisec"],
    chaptertitlefont: ["chapter-title"], chapternumberfont: ["chapter-number"],
    allsectionsfont: ["part", "chapter", "section", "subsection", "subsubsection", "paragraph", "subparagraph"]}
pub let SECTSTY_COMMANDS = [for (k, v at SECTSTY_FONTS) string(k)]
