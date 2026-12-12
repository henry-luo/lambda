// Public TeX and LaTeX parse facade (D10.2.2v2).
import host: .host
import reconstruct: .reconstruct
import digest: .digest
import math_host: .math_host

pub let host_options = host.host_options
pub let host_capture = host.host_capture
pub let host_kernel_preload = host.host_kernel_preload
pub let host_expl3_preload = host.host_expl3_preload

fn document_result(expanded, format) any^ {
    let interrupted = host.interrupt(expanded)^;
    if (interrupted != null) interrupted
    else document_value(expanded, format)
}

fn document_value(expanded, format) any^ {
    if (format == "tex") {
        // Native TeX returns diagnostics and local package names alongside expanded text.
        let built = reconstruct.reconstruct(expanded)^;
        if (built.issue != null) host.failure(built.issue)
        else {root:{text:built.text, messages:expanded.messages,
            diagnostics:expanded.diagnostic_records,
            packages:[for (entry in expanded.packages where entry.kind == "local") entry.name]},
            issue:null, unsupported:null}
    } else {
        let parsed = digest.digest(expanded)^;
        {root:parsed.ast, issue:parsed.issue, unsupported:parsed.unsupported}
    }
}

fn parse_document(source: string, options, format: string, budget: int, preload, checkpoint = null,
        capture_checkpoint: bool = false) any^ =>
    document_result(host.expand(source, host.document_options(options), budget,
        true, preload, checkpoint, capture_checkpoint)^, format)

pub fn tex(source: string, options = null, budget: int = 20000000, preload = null) any^ =>
    parse_document(source, options, "tex", budget, preload)

pub fn latex(source: string, options = null, budget: int = 20000000, preload = null) any^ =>
    parse_document(source, options, "latex", budget, preload)

pub fn math(source: string, options = null, budget: int = 20000000) any^ =>
    math_host.math(source, options, budget)

pub fn host_parse(source: string, options: map, format: string, preload, checkpoint) any^ =>
    if (format == "math") math_host.host_parse(source, options, format, preload, checkpoint)^
    else parse_document(source, options, format, 20000000, preload, checkpoint, true)
