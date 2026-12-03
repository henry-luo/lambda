// the Script host must keep sources and parsed results live across GC (D6.3.3).
let source = "alpha_1 + 2";
let expected = <math <subsup base:"alpha", sub:"1"> <operator value:"+"> "2">;
let archive = input("test/lambda/latex/fixtures/script_captured_member.zip")^;
let member = [for (entry in content(archive)^ where entry.name == "graph.dot") entry][0];
let member_source = input(member, "text")^;
let checks = [
    {name:"text", ok:parse(source, "math-ascii")^ == expected},
    {name:"binary", ok:parse(binary(source)^, {type:"math", flavor:"ascii"})^ == expected},
    {name:"flavor alias", ok:parse(source, {type:"math", flavor:"asciimath"})^ == expected},
    {name:"compound alias", ok:parse(source, "math-asciimath")^ == expected},
    {name:"captured", ok:input(member, "math-ascii")^ == parse(member_source, "math-ascii")^},
    {name:"failure", ok:parse("\\frac", "math-ascii") is error},
    {name:"invalid UTF-8", ok:parse(b'80', "math-ascii") is error}
];
[for (check in checks where check.ok != true) check.name]
