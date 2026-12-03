// D10.2.3: AsciiMath and TeX share the Script math digester.
import digest: lambda.doc.latex.tex_engine.digest

let source = "alpha_(b+c)^2 <= π\n";
let ascii = parse(source, {type:"math", flavor:"ascii"})^;
let archive = input("test/lambda/latex/fixtures/script_captured_member.zip")^;
let member = [for (entry in content(archive)^ where entry.name == "graph.dot") entry][0];
let member_source = input(member, "text")^;
let mathml = "<math xmlns=\"http://www.w3.org/1998/Math/MathML\"><mi>x</mi></math>";
let checks = [
    {name:"grouped identifiers, scripts and Unicode", ok:ascii == <math
        <subsup base:"alpha", sub:<group "b" <operator value:"+"> "c">, sup:"2">
        <relation value:"<="> <unicode_text value:"π">>},
    {name:"the asciimath flavor alias", ok:parse(source, {type:"math", flavor:"asciimath"})^ == ascii},
    {name:"the compound ascii type", ok:parse(source, "math-ascii")^ == ascii},
    {name:"the compound asciimath type", ok:parse(source, "math-asciimath")^ == ascii},
    {name:"binary input", ok:parse(binary(source)^, "math-ascii")^ == ascii},
    {name:"NUL bytes are rejected", ok:parse(b'780079', "math-ascii") is error},
    {name:"invalid UTF-8 is rejected", ok:parse(b'80', "math-ascii") is error and parse(b'ff', "math-ascii") is error},
    {name:"non-ASCII runs", ok:parse("你好😀 + αβ", "math-ascii")^ == <math
        <unicode_text value:"你好😀"> <operator value:"+"> <unicode_text value:"αβ">>},
    {name:"empty input", ok:parse("", "math-ascii")^ == null},
    {name:"file input", ok:input("test/lambda/math/fixtures/asciimath_sample.txt", "math-ascii")^ == ascii},
    {name:"captured member input", ok:input(member, "math-ascii")^ == parse(member_source, "math-ascii")^},
    {name:"captured member parse", ok:parse(member, {type:"math", flavor:"ascii"})^ == parse(member_source, "math-ascii")^},
    {name:"Script entry point", ok:digest.ascii_math(source)^.ast == ascii},
    {name:"shared fraction command", ok:parse("\\frac{a}{b}", "math-ascii")^ == parse("\\frac{a}{b}", "math")^},
    {name:"at-sign belongs to control names", ok:parse("\\alpha@foo", "math-ascii")^ == <math <command name:"alpha@foo">>},
    {name:"punctuation ends control names", ok:parse("\\alpha!", "math-ascii")^ == <math <symbol_command name:"alpha"> <raw_math_text value:"!">>},
    {name:"control symbol", ok:parse("\\$x", "math-ascii")^ == <math <escaped_symbol value:"$"> "x">},
    {name:"trailing escape", ok:parse("x\\", "math-ascii")^ == <math "x">},
    {name:"invalid fraction fails", ok:parse("\\frac", "math-ascii") is error},
    {name:"MathML still uses XML input", ok:parse(mathml, "math-mathml")^ == parse(mathml, {type:"math", flavor:"mathml"})^}
];
[for (check in checks where check.ok != true) check.name]
