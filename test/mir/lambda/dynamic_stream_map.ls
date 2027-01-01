// S1.6/D4.3.2: a dynamic projection is admitted by the typed callee,
// including a propagated result whose inferred binding uses a native lane.
type Stream = {reader: map, levels: map[], root_eof: bool}
fn configure(stream: Stream, catcodes: map, endline: int) Stream => {*:stream,
    reader: {*:stream.reader, catcodes: catcodes, endline: endline}}
fn record_package(st, valid: bool) any^ => if (valid) {*:st, loaded: true} else error("missing")
fn start_package(st, valid: bool) any^ {
    let recorded = record_package(st, valid)^;
    let source_input = recorded.input;
    let configured = configure(source_input, source_input.reader.catcodes, 32)^;
    let garbage = fill(128, "retain the configured stream")^;
    {input: configured, loaded: recorded.loaded}
}
let original = {input: {reader: {catcodes: {at: 12}, endline: 13}, levels: [], root_eof: false}};
let configured = start_package(original, true)^;
[configured.input.reader.endline == 32, configured.input.reader.catcodes.at == 12,
 original.input.reader.endline == 13, configured.loaded,
 start_package(original, false) is error,
 start_package({input: {reader: {catcodes: {}, endline: 13}, levels: []}}, true) is error,
 start_package({input: 42}, true) is error]
