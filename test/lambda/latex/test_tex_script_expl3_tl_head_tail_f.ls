import compare: ._tex_expl3_compare
import digest: lambda.doc.latex.tex_engine.digest
import expansion: lambda.doc.latex.tex_engine.expansion

fn check(body) any^ {
    let result = compare.check("\\ExplSyntaxOn" ++ body ++ "\\ExplSyntaxOff")^;
    result.issue == null and result.reconstruct_issue == null and result.text_match and
        result.messages_match and result.diagnostics_match
}

[for (body in [
    "\\def\\a{\\b}\\def\\b{abc}\\tl_head:f{\\a}/\\tl_tail:f{\\a}",
    "\\meaning\\exp_args:Nf/\\meaning\\tl_head:f/\\meaning\\tl_tail:f",
    "\\def\\a{X}\\exp_args:Nf\\use:n{a\\a}",
    "\\def\\a{X}\\def\\capture#1{\\def\\result{#1}\\meaning\\result}\\exp_args:Nf\\capture{a\\a}",
    "\\def\\a{X}\\exp_args:Nf\\use:n{~\\a}",
    "\\def\\a{X}\\exp_args:Nf\\use:n{{\\a}}",
    "\\def\\a{X}\\exp_args:Nf\\use:n{\\noexpand\\a}",
    "\\protected\\def\\a{X}\\exp_args:Nf\\use:n{\\a}",
    "\\def\\a{{ab}cd}\\tl_head:f{\\a}/\\tl_tail:f{\\a}",
    "\\def\\a{X}\\number`A\\noexpand\\a",
    "\\def\\a{abc}\\let\\h\\tl_head:f\\h{\\a}"
]) check(body)^];

let first = compare.expand("\\ExplSyntaxOn\\def\\a{abc}\\exp_args:Nf\\use:n{\\a}\\ExplSyntaxOff")^;
let guarded = digest.digest(first)^;
let resumed = expansion.resume(first, "X", "<second>", 100000)^;
let after = digest.digest(resumed)^;
[first.expl3_exp_args_f_seen, guarded.issue, guarded.unsupported,
 resumed.expl3_exp_args_f_seen, after.issue]
