// latex/css.ls — CSS stylesheet for LaTeX-to-HTML output

// ============================================================
// Default stylesheet (article class)
// ============================================================

pub let STYLESHEET = ".latex-document {
  --latex-serif: 'Computer Modern Serif', 'Latin Modern Roman', Georgia, serif;
  --latex-sans: 'Computer Modern Sans', 'Latin Modern Sans', sans-serif;
  --latex-mono: 'Computer Modern Typewriter', 'Latin Modern Mono', monospace;
  max-width: 800px;
  margin: 0 auto;
  padding: 2em;
  font-family: var(--latex-serif);
  font-size: 12pt;
  line-height: 1.6;
  color: #333;
}
.latex-document p {
  margin: 0.5em 0;
  text-align: justify;
  text-indent: 1.5em;
}
.latex-document p:first-child,
.latex-document h1 + p,
.latex-document h2 + p,
.latex-document h3 + p,
.latex-document h4 + p {
  text-indent: 0;
}
/* quote and verse set listparindent to 0; quotation indents every paragraph */
.latex-document .latex-quote p {
  text-indent: 0;
}
.latex-document .latex-quotation p {
  text-indent: 1.5em;
}
.latex-running-header, .latex-running-footer {
  display: grid; grid-template-columns: 1fr 1fr 1fr;
  align-items: center; font-size: 0.85em; line-height: 1.2;
}
.latex-running-header { margin-bottom: 1.5em; }
.latex-running-footer { margin-top: 1.5em; }
.latex-running-left { text-align: left; }
.latex-running-center { text-align: center; }
.latex-running-right { text-align: right; }
.latex-title { text-align: center; margin-bottom: 2em; }
.latex-title .title { font-size: 1.7em; font-weight: bold; margin-bottom: 0.3em; }
.latex-title .author { font-size: 1.1em; margin: 0.3em 0; }
.latex-title .date { font-size: 0.95em; color: #555; margin: 0.3em 0; }
.latex-document h1 { font-size: 1.6em; margin: 1.5em 0 0.6em; }
.latex-document h2 { font-size: 1.4em; margin: 1.3em 0 0.5em; }
.latex-document h3 { font-size: 1.2em; margin: 1.1em 0 0.4em; }
.latex-document h4 { font-size: 1.05em; margin: 1em 0 0.3em; font-style: italic; }
.latex-document h5 { font-size: 1em; margin: 0.8em 0 0.2em; font-style: italic; }
.sec-num { margin-right: 0.5em; }
.latex-abstract {
  margin: 1.5em 3em;
  font-size: 0.95em;
}
.latex-abstract .abstract-title {
  font-weight: bold;
  text-align: center;
  margin-bottom: 0.5em;
}
.latex-blockquote {
  margin: 1em 2em;
  font-style: italic;
}
.latex-center { text-align: center; }
.latex-flushleft { text-align: left; }
.latex-flushright { text-align: right; }
pre.latex-verbatim {
  font-family: var(--latex-mono, monospace);
  white-space: pre;
  background: #f8f8f8;
  border: 1px solid #e0e0e0;
  padding: 0.8em 1em;
  margin: 0.8em 0;
  overflow-x: auto;
  font-size: 0.9em;
  line-height: 1.4;
}
.latex-listing { margin: 0.8em 0; }
.latex-listing-caption { margin-bottom: 0.35em; font-weight: 600; }
.latex-listing-plain { margin: 0; white-space: pre; overflow-x: auto; line-height: 1.4; }
.latex-listing-numbered { margin: 0; white-space: pre; overflow-x: auto; line-height: 1.4; }
.latex-listing-line { display: flex; gap: 1em; }
.latex-listing-number { min-width: 2em; text-align: right; color: #666; user-select: none; }
.latex-listing-right .latex-listing-line { flex-direction: row-reverse; justify-content: flex-end; }
.latex-tcolorbox { margin: 0.6em 0; border-radius: 2px; }
.latex-boldmath { font-weight: 700; }
code.latex-code {
  font-family: var(--latex-mono, monospace);
}
.latex-footnote-ref {
  vertical-align: super;
  font-size: 0.75em;
  line-height: 0;
  text-decoration: none;
  color: #0066cc;
}
.latex-footnotes {
  border-top: 1px solid #ccc;
  margin-top: 2em;
  padding-top: 0.5em;
  font-size: 0.85em;
}
.latex-footnote { margin: 0.3em 0; }
.latex-footnote-num { font-weight: bold; margin-right: 0.3em; }
table.latex-tabular {
  border-collapse: collapse;
  margin: 1em auto;
}
table.latex-tabular td,
table.latex-tabular th {
  padding: 0.3em 0.8em;
}
.latex-makecell { display: inline-block; text-align: center; white-space: nowrap; }
/* A frame around a parbox aligns the framed box with the surrounding text. */
.latex-parbox,
.latex-fbox:has(> .latex-parbox) { vertical-align: middle; }
.latex-parbox[data-latex-pos='t'],
.latex-fbox:has(> .latex-parbox[data-latex-pos='t']) { vertical-align: text-top; }
.latex-parbox[data-latex-pos='b'],
.latex-fbox:has(> .latex-parbox[data-latex-pos='b']) { vertical-align: text-bottom; }
.latex-fbox > .latex-parbox { vertical-align: top; }
.latex-diagonal-cell {
  display: inline-grid;
  grid-template-areas: 'cell';
  min-height: 3em;
  padding: 0.15em 0.3em;
  background: linear-gradient(to bottom right, transparent calc(50% - 0.5px), currentColor 50%, transparent calc(50% + 0.5px));
}
.latex-diagonal-cell.slash {
  background: linear-gradient(to top right, transparent calc(50% - 0.5px), currentColor 50%, transparent calc(50% + 0.5px));
}
.latex-diagonal-upper { grid-area: cell; justify-self: end; align-self: start; }
.latex-diagonal-lower { grid-area: cell; justify-self: start; align-self: end; }
table.latex-tabular .hline-top { border-top: 1px solid black; }
table.latex-tabular .hline-bottom { border-bottom: 1px solid black; }
table.latex-tabular tr.latex-hline + tr > td { border-top: 1px solid black; }
/* A closing rule has no following cells, so its top edge collapses with the row above. */
table.latex-tabular tr.latex-hline:last-child { border-top: 1px solid black; }
table.latex-tabular tr.latex-toprule + tr > td { border-top: 2px solid black; }
table.latex-tabular tr.latex-midrule + tr > td { border-top: 1px solid black; }
table.latex-tabular tr.latex-bottomrule { border-bottom: 2px solid black; }
table.latex-tabular tr.latex-cmidrule .latex-cmidrule-line { border-top: 1px solid black; height: 0; }
table.latex-tabular tr.latex-cmidrule td { padding-top: 0; padding-bottom: 0; }
table.latex-tabular tr.latex-addlinespace td { padding: 0; border: 0; }
table.latex-tabular tr.latex-hhline td,
table.latex-tabular tr.latex-colored-rule td { padding: 0; height: 0; line-height: 0; }
.latex-threeparttable { display: table; margin: 0 auto; }
.latex-threeparttable > .latex-caption,
.latex-threeparttable > .latex-tablenotes { display: table-caption; caption-side: bottom; }
.latex-threeparttable > .latex-caption:first-child { caption-side: top; }
.latex-tablenotes { font-size: 0.8em; text-align: left; margin-top: 0.3em; }
.latex-tablenote { padding-left: var(--latex-tnote-hang, 1em); text-indent: calc(0px - var(--latex-tnote-hang, 1em)); }
.latex-tnote { font-style: italic; }
.latex-document .latex-indent-after + p { text-indent: 1.5em; }
.latex-adjustbox img { max-width: 100%; }
.latex-pdfpage { margin: 1em 0; text-align: center; break-inside: avoid; }
table.latex-tabular td.latex-si-column { text-align: right; font-variant-numeric: tabular-nums; white-space: nowrap; }
table.latex-tabular .latex-si-whole { text-align: right; }
table.latex-tabular .latex-si-point, table.latex-tabular .latex-si-fraction { text-align: left; }
table.latex-tabular tr.latex-toprule,
table.latex-tabular tr.latex-midrule,
table.latex-tabular tr.latex-bottomrule,
table.latex-tabular tr.latex-hline,
table.latex-tabular tr.latex-cmidrule { height: 0; line-height: 0; }
.latex-figure {
  margin: 1.5em auto;
  text-align: center;
}
.latex-image-frame > svg { display: block; width: 100%; height: 100%; }
.latex-image-width > svg { height: auto; }
.latex-image-height > svg { width: auto; }
.latex-caption {
  margin-top: 0.5em;
  font-size: 0.9em;
}
.latex-caption .caption-label { font-weight: bold; margin-right: 0.5em; }
.math-display-container {
  text-align: center;
  margin: 1em 0;
}
.latex-equation {
  display: flex;
  align-items: center;
  justify-content: center;
  position: relative;
  margin: 1em 0;
}
.latex-eq-number { position: absolute; right: 1em; }
.latex-align { display: table; margin: 1em auto; border-spacing: 0 0.25em; }
.latex-align-multline { width: 100%; }
.latex-align-row { display: table-row; }
.latex-align-cell { display: table-cell; padding: 0 0.25em; }
.latex-align-number { display: table-cell; padding-left: 1em; text-align: right; white-space: nowrap; }
.latex-multicol {
  column-gap: 2em;
}
.latex-toc { margin: 1em 0 2em; }
.latex-toc .toc-title { font-size: 1.4em; font-weight: bold; margin-bottom: 0.5em; }
.latex-toc ul { list-style: none; padding-left: 0; }
.latex-toc li { margin: 0.2em 0; }
.latex-toc .toc-l2 { padding-left: 1.5em; }
.latex-toc .toc-l3 { padding-left: 3em; }
.latex-toc .toc-l4 { padding-left: 4.5em; }
.latex-toc a { text-decoration: none; color: inherit; }
.latex-toc a:hover { text-decoration: underline; }
.latex-sf { font-family: var(--latex-sans, sans-serif); }
.latex-sc { font-variant: small-caps; }
.latex-sl { font-style: oblique; }
.latex-rm { font-family: var(--latex-serif, serif); }
.latex-resizebox > table { width: 100%; }
.latex-float { margin: 1em 0; }
.latex-float, .latex-float-style-ruled, .latex-float-style-plaintop, .latex-float-style-boxed {
  display: flex; flex-direction: column; }
.latex-float-style-ruled { border-top: 0.8pt solid; border-bottom: 0.8pt solid; padding: 0.2em 0; }
.latex-float-style-ruled > .latex-caption { order: -1; text-align: left; border-bottom: 0.4pt solid; margin: 0 0 0.3em; }
.latex-float-style-plaintop > .latex-caption { order: -1; }
.latex-float-style-boxed { border: 0.4pt solid; padding: 0.4em; }
.latex-algorithmic { padding-left: 2.5em; text-align: left; }
.latex-alg-line { position: relative; line-height: 1.4; }
.latex-alg-number { position: absolute; left: -2.5em; width: 2em; text-align: right; font-size: 0.8em; }
.latex-alg-comment { float: right; }
.latex-alg-name, .latex-alg-call .latex-alg-name { font-variant: small-caps; }
.latex-list { list-style-type: none; padding-left: 2em; }
/* paralist's run-in items are indented paragraphs; inline items run into the text */
.latex-runin .latex-runin-item { margin: 0; text-indent: 1.5em; }
.latex-inpara-item .latex-item-label { margin-right: 0; }
.latex-tabbing { border-collapse: collapse; margin: 0.5em 0; }
.latex-tabbing td { padding: 0 1em 0 0; vertical-align: baseline; }
.latex-and { display: inline-block; width: 2em; }
.latex-thanks { text-align: left; font-size: 0.85em; margin-top: 1em; }
.latex-thanks p { margin: 0.2em 0; text-indent: 0; }
.latex-titlepage { break-after: page; }
.latex-fill-line { display: flex; flex-wrap: wrap; align-items: baseline; }
.latex-hfill { flex: 1 1 0; }
.latex-dotfill { flex: 1 1 0; min-width: 1em; margin: 0 0.25em; border-bottom: 1px dotted currentColor; }
.latex-hrulefill { flex: 1 1 0; min-width: 1em; border-bottom: 0.4pt solid currentColor; }
.latex-indent { display: inline-block; width: 1.5em; }
.latex-centerline { text-align: center; }
.latex-twocolumn { column-count: 2; column-gap: 2em; }
.latex-twocolumn .latex-title, .latex-twocolumn .latex-span-all { column-span: all; }
.latex-up { font-style: normal; }
.latex-md { font-weight: normal; }
.latex-normal { font-style: normal; font-weight: normal; font-variant: normal; }
.latex-itshape { font-style: italic; }
.latex-bfseries { font-weight: bold; }
.latex-ttfamily { font-family: var(--latex-mono, monospace); }
.latex-rmfamily { font-family: var(--latex-serif, serif); }
.latex-sffamily { font-family: var(--latex-sans, sans-serif); }
.latex-scshape { font-variant: small-caps; }
.latex-slshape { font-style: oblique; }
.latex-upshape { font-style: normal; }
.latex-mdseries { font-weight: normal; }
.latex-centering { text-align: center; }
.latex-raggedright { text-align: left; }
.latex-raggedleft { text-align: right; }
.latex-part-heading {
  text-align: center;
  font-size: 2em;
  font-weight: bold;
  margin: 3em 0 2em;
  page-break-before: always;
}
.latex-chapter-heading {
  font-size: 1.8em;
  font-weight: bold;
  margin: 2em 0 1em;
  page-break-before: always;
}
table.latex-tabular td[colspan],
table.latex-tabular td[rowspan] {
  font-weight: inherit;
}
.latex-book .latex-title { margin-bottom: 3em; }
.latex-report .latex-title { margin-bottom: 3em; }
.latex-report .latex-abstract {
  margin: 2em 4em;
  page-break-after: always;
}
.latex-theorem {
  margin: 1em 0;
  font-style: italic;
}
.latex-theorem .theorem-head,
.latex-theorem .latex-theorem-head {
  font-weight: bold;
  font-style: normal;
  margin-right: 0.5em;
}
.latex-definition, .latex-example, .latex-remark {
  font-style: normal;
}
.latex-theorem-style-definition { font-style: normal; }
.latex-theorem-style-remark { font-style: normal; }
.latex-theorem-style-remark .latex-theorem-head { font-weight: normal; font-style: italic; }
.latex-proof {
  margin: 1em 0;
}
.latex-proof .proof-head {
  font-style: italic;
  margin-right: 0.5em;
}
.latex-prooftree { display: table; margin: 1.2em auto; text-align: center; }
.latex-proof-branch { display: inline-flex; flex-direction: column; align-items: center; }
.latex-proof-premises { display: flex; align-items: flex-end; gap: 1.5em; }
.latex-proof-conclusion { display: inline-block; position: relative; min-width: 100%;
  box-sizing: border-box; border-top: 1px solid currentColor; padding: 0.3em 0.5em 0; }
.latex-proof-axiom { border-top: 0; padding-top: 0; }
.latex-proof-label { position: absolute; left: calc(100% + 0.3em); top: -0.75em;
  white-space: nowrap; }
.latex-semantic-display { overflow-x: auto; text-align: center; }
.latex-semantic-rule { display: inline-flex; flex-direction: column; align-items: center;
  position: relative; vertical-align: middle; margin: 0 0.2em; white-space: nowrap; }
.latex-semantic-premises { display: flex; align-items: flex-end; gap: 1em;
  padding: 0 0.35em 0.25em; }
.latex-semantic-premise { display: inline-block; }
.latex-semantic-conclusion { box-sizing: border-box; min-width: 100%;
  border-top: 1px solid currentColor; padding: 0.25em 0.35em 0; }
.latex-semantic-rule-narrow .latex-semantic-conclusion { min-width: 0; }
.latex-semantic-rule-name { position: absolute; left: calc(100% + 0.25em);
  top: 50%; font-size: 0.8em; }
.latex-semantic-predicate { display: inline-flex; align-items: baseline; gap: 0.15em; }
.latex-semantic-expression { font-family: 'Computer Modern Typewriter', monospace; }
.latex-semantic-arrow { display: inline-flex; position: relative; margin: 0 0.2em; }
.latex-semantic-arrow sup { position: absolute; bottom: 0.9em; left: 0; font-size: 0.7em; }
.latex-semantic-arrow sub { position: absolute; top: 0.75em; right: -0.4em; font-size: 0.7em; }
.latex-textcolor, .latex-color { }
.latex-colorbox { padding: 0.1em 0.2em; }
.latex-fcolorbox { padding: 0.1em 0.2em; }
.latex-itemize { padding-left: 2em; --latex-itemsep: 0; --latex-parsep: 0; }
.latex-enumerate { padding-left: 2em; --latex-itemsep: 0; --latex-parsep: 0; }
.latex-description { padding-left: 2em; --latex-itemsep: 0.3em; --latex-parsep: 0; }
.latex-itemize > li, .latex-enumerate > li { margin-bottom: var(--latex-itemsep, 0); }
.latex-description > dd { margin-bottom: var(--latex-itemsep, 0.3em); }
.latex-itemize > li > p, .latex-enumerate > li > p, .latex-description > dd > p {
  margin-top: var(--latex-parsep, 0); margin-bottom: var(--latex-parsep, 0);
}
.latex-description dt { font-weight: bold; }
.latex-description dd { margin-left: 1.5em; margin-bottom: 0.3em; }
.latex-itemize { list-style-type: disc; }
.latex-itemize .latex-itemize { list-style-type: '\\2013\\0020'; }
.latex-itemize .latex-itemize .latex-itemize { list-style-type: '\\2217\\0020'; }
.latex-itemize .latex-itemize .latex-itemize .latex-itemize { list-style-type: '\\00B7\\0020'; }
.latex-enumerate { list-style-type: decimal; }
.latex-enumerate .latex-enumerate { list-style-type: lower-alpha; }
.latex-enumerate .latex-enumerate .latex-enumerate { list-style-type: lower-roman; }
.latex-enumerate .latex-enumerate .latex-enumerate .latex-enumerate { list-style-type: upper-alpha; }
.latex-enumerate .latex-enumerate.latex-enumerate-default > li::marker { content: '(' counter(list-item, lower-alpha) ') '; }
.latex-enumerate .latex-enumerate .latex-enumerate.latex-enumerate-default > li::marker { content: counter(list-item, lower-roman) '. '; }
.latex-enumerate .latex-enumerate .latex-enumerate .latex-enumerate.latex-enumerate-default > li::marker { content: counter(list-item, upper-alpha) '. '; }
.latex-enumerate-alpha-paren > li::marker { content: counter(list-item, lower-alpha) ') '; }
.latex-item-label { font-weight: normal; margin-right: 0.3em; }
.latex-logo { font-family: 'Computer Modern Serif', 'Latin Modern Roman', Georgia, serif; }
.latex-logo sup { font-size: 0.85em; vertical-align: 0.15em; margin-left: -0.36em; margin-right: -0.15em; }
.latex-logo sub { font-size: 0.7em; vertical-align: -0.5ex; margin-left: -0.15em; margin-right: -0.12em; }
.tex-logo { font-family: 'Computer Modern Serif', 'Latin Modern Roman', Georgia, serif; }
.tex-logo sub { font-size: 0.7em; vertical-align: -0.5ex; margin-left: -0.15em; margin-right: -0.12em; }
.latex-2e { font-size: 0.8em; vertical-align: -0.2em; margin-left: 0.05em; }
"

// return the stylesheet
pub fn get_stylesheet() {
    STYLESHEET
}
