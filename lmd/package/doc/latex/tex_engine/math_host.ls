// Standalone math needs the TeX kernel and shared math digester (D10.2.3).
import host: .host
import expansion: .expansion
import digest: .math_digest

fn math_result(parsed) => {root:parsed.ast, issue:parsed.issue, unsupported:parsed.unsupported}

fn expand_math(source: string, options, budget: int, preload, checkpoint = null,
        capture_checkpoint: bool = false) any^ {
    let configured = {*:expansion.options_map(options), math_mode:true};
    let expanded = host.expand(source, configured, budget, false, preload, checkpoint, capture_checkpoint)^;
    let interrupted = host.interrupt(expanded)^;
    return if (interrupted != null) interrupted else math_result(digest.math(expanded)^)
}

fn parse_math(source: string, options, budget: int, preload, checkpoint = null,
        capture_checkpoint: bool = false) any^ {
    if (len(source) == 0) { return {root:null, issue:null, unsupported:null} }
    let parsed = digest.try_raw_math(source)^;
    return if (parsed != null) math_result(parsed)
        else expand_math(source, options, budget, preload, checkpoint, capture_checkpoint)^
}

pub fn math(source: string, options = null, budget: int = 20000000) any^ =>
    parse_math(source, options, budget, null)

pub fn host_parse(source: string, options: map, format: string, preload, checkpoint) any^ =>
    parse_math(source, options, 20000000, preload, checkpoint, true)

pub fn host_expand_parse(source: string, options: map, preload, checkpoint) any^ =>
    expand_math(source, options, 20000000, preload, checkpoint, true)
