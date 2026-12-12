// Shared math token and source-span digestion (D10.2.2v2, D10.2.3).
import utf8: lambda.io.utf8
import tex_reader: .reader
import rebuild: .reconstruct

pub type Digested = {ast: element?, issue: string?, unsupported?: string?, complete?: bool}
type GroupScan = {issue: string?, end: int, index?: int, tokens?: map[], start_offset?: int,
    end_offset?: int, file?: int?, direct?: bool}
pub fn control(token, name) => token != null and token.kind == "control" and token.value == name
pub fn opening(token) => token != null and token.kind == "char" and token.cat == 1
pub fn closing(token) => token != null and token.kind == "char" and token.cat == 2
pub fn unsupported(index, name) => {index: index, issue: "latex-digest-unsupported", unsupported: name}

// Mapped tokens share the immutable bytes of the reconstructed output.
pub fn mapped_bytes(value) any^ => if (value.output_bytes is binary) value.output_bytes
    else binary(value.output_text)

pub fn group_end(tokens: map[], index: int, depth: int) GroupScan^ {
    // Group failures can propagate through inline parsing, which requires an index.
    if (index >= len(tokens)) {end: index, index: index, issue: "latex-digest-unclosed-group"}
    else {
        let token = tokens[index];
        let next = depth + if (opening(token)) 1 else if (closing(token)) -1 else 0;
        if (next == 0) {end: index + 1, issue: null}
        else group_end(tokens, index + 1, next)
    }
}

pub fn read_group(tokens: map[], index: int) GroupScan^ {
    if (index >= len(tokens) or not opening(tokens[index]))
        {issue: "latex-digest-expected-group", end: index, index: index}
    else {
        let end = group_end(tokens, index + 1, 1)^;
        // asciimath retains an unterminated braced argument through end of input.
        if (end.issue != null and tokens[index].ascii_math == true)
            {issue:null, end:len(tokens), tokens:slice(tokens,index + 1,len(tokens)),
                start_offset:tokens[index].start, end_offset:tokens[len(tokens) - 1].end,
                file:tokens[index].file, direct:false, recovered:true}
        else if (end.issue != null) end
        else {issue: null, end: end.end, tokens: slice(tokens, index + 1, end.end - 1),
            start_offset: tokens[index].start, end_offset: tokens[end.end - 1].end,
            file: tokens[index].file, direct: tokens[index].direct == true and tokens[end.end - 1].direct == true and
                tokens[index].file == tokens[end.end - 1].file}
    }
}

pub fn plain_group(group) => not any([for (token in group.tokens) token.kind != "char" or token.cat == 1 or token.cat == 2])
pub fn group_text(group) => join([for (token in group.tokens) token.value], "")
pub fn append_text(items, text) => if (text == "") items else [*items, text]

// nested native groups scan raw inline bytes before the inline command parser.
pub fn inline_group_safe(bytes, nested) any^ {
    if (not nested) true else {
        let curly = scan_group_bytes(bytes,0,1,false,false,123,125)^;
        let bracket = scan_group_bytes(bytes,0,1,false,false,91,93)^;
        let paren = scan_group_bytes(bytes,0,1,false,false,40,41)^;
        all([for (scan in [curly,bracket,paren])
            not scan.closed and scan.depth == 1 and not scan.comment and not scan.escaped])
    }
}

pub fn inline_code_node(name, offset, starred, options, language, raw, body) =>
    <[name] source_offset:offset, *:if(starred){starred:true}else{},
        *:if(options==null){}else{options_raw:options}, *:if(language==null){}else{language:language},
        raw_source:raw, *(if(body=="")[] else [body])>

// native parses the reconstructed raw command, with its offset mapped to the source.
pub fn verb_element(token, index, nested) any^ {
    if (token.value != "verb" or token.output_text == null or token.output_start == null or token.output_end == null or
            token.output_segments == null) unsupported(index, "verbatim source mapping")
    else {
        let bytes = slice(mapped_bytes(token)^,token.output_start,token.output_end);
        let raw = utf8.decode(bytes) ^ {null};
        let starred = len(bytes) > 5 and bytes[5] == 42;
        let delimiter = if (starred) 6 else 5;
        if (raw == null or not starts_with(raw,"\\verb") or len(bytes) < delimiter + 2 or
                bytes[delimiter] != bytes[len(bytes) - 1]) unsupported(index, "verbatim source mapping")
        else {
            let safe = inline_group_safe(bytes,nested)^;
            let body = utf8.decode(slice(bytes,delimiter + 1,len(bytes) - 1)) ^ {null};
            let offset = rebuild.map_offset(token.output_segments,token.output_start)^;
            if (body == null or not safe) unsupported(index, "verbatim group source mapping")
            else {issue:null,node:inline_code_node("verb",offset,starred,null,null,raw,body)}
        }
    }
}

pub fn dollar(token) => token != null and token.kind == "char" and token.cat == 3
fn math_digit(token) any^ => token != null and token.kind == "char" and len(token.value) == 1 and
    ord(token.value) >= 48 and ord(token.value) <= 57
fn math_letter(token) any^ => token != null and token.kind == "char" and len(token.value) == 1 and
    ((ord(token.value) >= 65 and ord(token.value) <= 90) or (ord(token.value) >= 97 and ord(token.value) <= 122))

pub fn math_close(tokens, index, display, closing = null) any^ {
    if (index >= len(tokens)) {issue: "latex-digest-unclosed-math", index: index}
    else if (closing != null and control(tokens[index], closing)) {issue: null, index: index, end: index + 1}
    else if (closing == null and dollar(tokens[index])) {
        if (not display) {issue: null, index: index, end: index + 1}
        else if (index + 1 < len(tokens) and dollar(tokens[index + 1])) {issue: null, index: index, end: index + 2}
        else unsupported(index, "display math delimiter")
    }
    else math_close(tokens, index + 1, display, closing)
}

fn math_number(tokens, index, text = "") any^ {
    if (index >= len(tokens) or not (math_digit(tokens[index]) or
        (tokens[index].kind == "char" and tokens[index].value == "."))) {index: index, text: text}
    else math_number(tokens, index + 1, text ++ tokens[index].value)
}

// native math adjacency follows reconstructed bytes when expansion crosses sources.
fn math_adjacent(left, right) =>
    if (left.output_text != null and right.output_text != null and left.output_end != null and right.output_start != null)
        left.output_end == right.output_start
    else left.direct == true and right.direct == true and left.file == right.file and left.end == right.start

fn math_positioned(token) => token.direct == true or
    (token.output_text != null and token.output_start != null and token.output_end != null)

fn math_unicode(token) any^ => token != null and token.kind == "char" and
    len(token.value) == 1 and ord(token.value) >= 128

// Native math groups adjacent raw-marker or non-ASCII bytes into one atom.
fn math_text_run(tokens, index, kind: string, text = "", previous = null) any^ {
    if (index >= len(tokens)) {issue: null, index: index, text: text}
    else {
        let token = tokens[index];
        let member = if (kind == "unicode") math_unicode(token)^ else if (kind == "word") math_letter(token) else
            token.kind == "char" and (contains(["#", "!"], token.value) or math_digit(token));
        let mapped = math_positioned(token) and (previous == null or math_positioned(previous));
        if (not member) {issue: null, index: index, text: text}
        else if (not mapped) unsupported(index, if (kind == "unicode") "math unicode source mapping" else "math raw text source mapping")
        else if (previous != null and not math_adjacent(previous, token)) {issue: null, index: index, text: text}
        else math_text_run(tokens, index + 1, kind, text ++ token.value, token)
    }
}
fn math_raw_run(tokens, index) any^ => math_text_run(tokens, index, "raw")

fn flush_math_strings(items, run) => if (len(run) == 0) items
    else if (len(run) == 1) [*items, run[0]] else [*items, run]

pub fn math_content(items, index = 0, out = [], run = []) any^ {
    if (index >= len(items)) flush_math_strings(out, run)
    else if (items[index] is string) math_content(items, index + 1, out, [*run, items[index]])
    else math_content(items, index + 1, [*flush_math_strings(out, run), items[index]], [])
}

// Native math scans reconstructed bytes, including whitespace emitted with catcode 12 by readline.
fn math_space(token) any^ => token.kind == "char" and (token.cat == 10 or
    (token.value <= " " and contains([" ", "\t", "\r", "\n", chr(11), chr(12)], token.value)))
fn math_nonspace(tokens, index) any^ => if (index < len(tokens) and math_space(tokens[index])^)
    math_nonspace(tokens, index + 1) else index

// Math options contain math lists, including controls and nested groups.
fn math_optional(tokens, index) any^ {
    if (index >= len(tokens) or tokens[index].kind != "char" or tokens[index].value != "[")
        {issue:null,present:false,end:index}
    else {*:read_generic_delimited(tokens,index,"[","]","latex-digest-unclosed-optional")^,present:true}
}

// match delimiter pairs only at the current brace and left/right nesting level.
fn math_delimiter_boundary(tokens, index, nested = 0, braces = 0) any^ {
    if (index >= len(tokens)) {index: index, kind: "end"}
    else {
        let token = tokens[index];
        if (braces == 0 and control(token, "right") and nested == 0) {index: index, kind: "right"}
        else if (braces == 0 and control(token, "middle") and nested == 0) {index: index, kind: "middle"}
        else {
            let next_braces = braces + if (opening(token)) 1 else if (closing(token)) -1 else 0;
            // a braced left token recovers as an ordinary atom and does not open a pair.
            let next_nested = if (braces != 0) nested
                else if (control(token, "left") and not opening(tokens[math_nonspace(tokens, index + 1)^])) nested + 1
                else if (control(token, "right")) nested - 1 else nested;
            math_delimiter_boundary(tokens, index + 1, next_nested, next_braces)
        }
    }
}
fn math_delimiter_control(name) => contains(["{", "}", "|", "vert", "Vert",
    "lvert", "rvert", "lVert", "rVert", "langle", "rangle", "lbrace", "rbrace", "lceil", "rceil",
    "lfloor", "rfloor", "uparrow", "downarrow", "updownarrow", "Uparrow", "Downarrow", "Updownarrow",
    "backslash", "arrowvert", "Arrowvert", "bracevert", "lmoustache", "rmoustache", "lgroup", "rgroup",
    "lbrack", "rbrack", "lparen", "rparen"], name)

fn math_has_delimiter(token) bool^ =>
    (token.kind == "char" and contains(["(", ")", "[", "]", "{", "}", "|", "<", ">", "/", "."], token.value)) or
    (token.kind == "control" and math_delimiter_control(token.value))

fn math_delimiter_token(tokens, index, allow_braced = false) any^ {
    let at = math_nonspace(tokens, index)^;
    if (at >= len(tokens)) {issue: null, index: at, value: "."}
    else if (allow_braced and opening(tokens[at])) {
        let group = read_group(tokens, at)^;
        if (group.issue != null) group
        else if (len(group.tokens) == 0 and math_adjacent(tokens[at], tokens[group.end - 1]))
            {issue: null, index: group.end, value: ""}
        else {
            let inner_at = math_nonspace(group.tokens, 0)^;
            let comments = any([for (token in group.tokens) token.kind == "source-comment"]);
            if (comments or inner_at + 1 != len(group.tokens) or
                not math_adjacent(group.tokens[inner_at], tokens[group.end - 1])) unsupported(at, "braced math delimiter")
            else {
                let inner = math_delimiter_token(group.tokens, inner_at)^;
                if (inner.issue != null) inner else {issue: null, index: group.end, value: inner.value}
            }
        }
    }
    else {
        let token = tokens[at];
        let char_ok = token.kind == "char" and not opening(token) and (allow_braced or not closing(token)) and
            len(token.value) == 1 and ord(token.value) < 128;
        if (char_ok) {issue: null, index: at + 1, value: token.value}
        else if (token.kind == "control") {issue: null, index: at + 1, value: "\\" ++ token.value}
        else unsupported(at, "math delimiter")
    }
}
fn math_delimiter_body(tokens, index, items = []) any^ {
    let boundary = math_delimiter_boundary(tokens, index)^;
    let section = math_atoms(slice(tokens, index, boundary.index))^;
    if (section.issue != null) section
    else {
        let combined = [*items, *section.items];
        if (boundary.kind == "end") {issue: null, index: boundary.index, right: ".", items: combined}
        else {
            let at = math_nonspace(tokens, boundary.index + 1)^;
            let has_delimiter = boundary.kind == "right" or (at < len(tokens) and math_has_delimiter(tokens[at])^);
            let delimiter = if (has_delimiter) math_delimiter_token(tokens, at, true)^
                else {issue:null, index:at};
            if (delimiter.issue != null) delimiter
            else if (boundary.kind == "right")
                {issue: null, index: delimiter.index, right: delimiter.value, items: combined}
            // an invalid middle delimiter leaves its following token in the math list.
            else {
                let middle = if (has_delimiter) <middle_delim delim:delimiter.value> else <middle_delim>;
                math_delimiter_body(tokens, delimiter.index, [*combined, middle])
            }
        }
    }
}
fn math_delimiter_group(tokens, index) any^ {
    let at = math_nonspace(tokens, index + 1)^;
    if (opening(tokens[at])) {
        // keep the first atom of a braced left token, as the native recovery did.
        let start = math_nonspace(tokens, at + 1)^;
        let first = if (start < len(tokens)) math_primary(tokens, start)^ else {issue:null, index:start};
        if (first.issue != null) first
        else {
            let end = first.index;
            let after = if (end < len(tokens) and closing(tokens[end]) and
                math_adjacent(tokens[end - 1], tokens[end])) end + 1 else end;
            {issue:null, index:after, value:<_seq <ERROR "\\left"> first.value>}
        }
    }
    else {
        let left = math_delimiter_token(tokens, at)^;
        if (left.issue != null) left
        else {
            let body = math_delimiter_body(tokens, left.index)^;
            if (body.issue != null) body
            else {issue: null, index: body.index,
                value: <delimiter_group left: left.value, right: body.right, *math_content(body.items)^>}
        }
    }
}

// command arguments use the same atom and group rules as scripts.
fn math_arguments(tokens, index, count, items = []) any^ {
    if (count == 0) {issue: null, index: index, items: items}
    else {
        let arg = math_script_arg(tokens, index)^;
        if (arg.issue != null) arg
        else math_arguments(tokens, arg.index, count - 1, [*items, arg.value])
    }
}

fn math_dimension_signs(tokens, index) any^ =>
    if (index < len(tokens) and tokens[index].kind == "char" and contains(["+", "-"], tokens[index].value))
        math_dimension_signs(tokens, math_nonspace(tokens,index + 1)^) else index
fn math_dimension_digits(tokens, index) any^ =>
    if (index < len(tokens) and (math_digit(tokens[index]) or
        (tokens[index].kind == "char" and tokens[index].value == ".")))
        math_dimension_digits(tokens,index + 1) else index
fn math_dimension_tail(tokens, index) any^ =>
    if (index < len(tokens) and not (tokens[index].kind == "char" and tokens[index].cat == 10))
        math_dimension_tail(tokens,index + 1) else index

fn math_dimension_argument(tokens, index) any^ {
    let at = math_nonspace(tokens, index)^;
    if (at >= len(tokens)) unsupported(at, "math dimension argument")
    else if (opening(tokens[at])) {
        let group = read_group(tokens, at)^;
        if (group.issue != null) group
        else {
            let raw = output_between(tokens[at], tokens[group.end - 1])^;
            if (raw == null) unsupported(at, "math dimension source mapping")
            else {issue:null, index:group.end, value:raw}
        }
    }
    else {
        let numeric_start = math_dimension_signs(tokens,at)^;
        let digits = math_dimension_digits(tokens,numeric_start)^;
        let unit = if (digits > numeric_start) math_nonspace(tokens,digits)^ else digits;
        let end = if (digits == numeric_start) math_dimension_tail(tokens,at)^
            else if (unit + 1 < len(tokens) and math_letter(tokens[unit]) and math_letter(tokens[unit + 1])) unit + 2
            else unit;
        let first = tokens[at];
        let final_token = if (end > at) tokens[end - 1] else null;
        if (final_token == null or first.output_text == null or first.output_start == null or final_token.output_end == null)
            unsupported(at, "math dimension source mapping")
        else {issue:null, index:end,
            value:utf8.decode(slice(mapped_bytes(first)^,first.output_start,final_token.output_end))^}
    }
}

// generic math commands consume adjacent or space-separated groups as children.
fn math_generic_arguments(tokens, index, items = [], raw_args = null) any^ {
    let at = math_nonspace(tokens, index)^;
    let done = {issue:null, index:at, items:items, raw_args:raw_args};
    if (at >= len(tokens)) done
    else if (opening(tokens[at])) {
        let arg = math_script_arg(tokens, at)^;
        if (arg.issue != null) arg
        else {
            // extension metadata retains the spelling between the braces, including whitespace.
            let capture = raw_args != null and len(raw_args) < 2;
            let raw = if (capture) output_between(tokens[at], tokens[arg.index - 1])^ else null;
            if (capture and raw == null) unsupported(at, "math extension argument source mapping")
            else math_generic_arguments(tokens, arg.index, [*items, arg.value],
                if (capture) [*raw_args, raw] else raw_args)
        }
    }
    else if (tokens[at].kind == "char" and tokens[at].value == "[") {
        let arg = read_generic_delimited(tokens, at, "[", "]", "latex-digest-unclosed-optional")^;
        // An unmatched bracket remains punctuation after the command.
        if (arg.issue == "latex-digest-unclosed-optional") done
        else if (arg.issue != null) arg
        else {
            let content = math_atoms(arg.tokens)^;
            if (content.issue != null) content
            else math_generic_arguments(tokens, arg.end, [*items, <brack_group *math_content(content.items)^>], raw_args)
        }
    }
    else done
}

// Math digestion follows the native parser's standard lexical categories.
pub fn math_source_reader(raw) => {*:tex_reader.reader(raw),
    catcodes:{'{':1,'}':2,'$':3,'&':4,'#':6,'^':7,'_':8,'\t':10,'~':13}}

// Raw TeX commands occupy one expansion token, but math digestion sees their emitted groups.
fn math_raw_command(tokens, index) any^ {
    let token = tokens[index];
    if (token.output_text == null or token.output_start == null or token.output_end == null)
        unsupported(index, "math raw command source mapping")
    else {
        let raw = utf8.decode(slice(mapped_bytes(token)^,token.output_start,token.output_end))^;
        let reader = math_source_reader(raw);
        let read = span_tokens(reader,0,len(binary(raw)^))^;
        let positioned = [for (part in read) {*:part,output_text:raw,output_start:part.start,output_end:part.end}];
        if (len(positioned) == 0 or not control(positioned[0],token.value))
            unsupported(index, "math raw command source mapping")
        else {
            let inner = math_generic_arguments(positioned,1)^;
            if (inner.issue != null) inner
            else if (inner.index != len(positioned)) unsupported(index, "math raw command source mapping")
            else {
                let following = math_generic_arguments(tokens,index + 1)^;
                if (following.issue != null) following
                else {
                    let items = [*inner.items, *following.items];
                    {issue:null,index:following.index,value:<command name:token.value, *items>}
                }
            }
        }
    }
}

// Matrix separators delimit independent math lists; nested environments own
// their own separators and a row break can carry a raw spacing argument.
fn math_matrix_boundary(tokens, index, braces = 0, environments = 0) any^ {
    if (index >= len(tokens)) {kind:"end", index:index}
    else {
        let token = tokens[index];
        if (braces == 0 and token.kind == "control" and contains(["begin", "end"], token.value)) {
            let at = math_nonspace(tokens,index + 1)^;
            let group = read_group(tokens,at)^;
            if (group.issue != null) group
            else math_matrix_boundary(tokens,group.end,braces,environments + if (token.value == "begin") 1 else -1)
        }
        else if (braces == 0 and environments == 0 and token.kind == "char" and token.value == "&")
            {kind:"column", index:index}
        else if (braces == 0 and environments == 0 and token.kind == "control" and
                (token.value == "\\" or token.value == "cr")) {kind:"row", index:index}
        else math_matrix_boundary(tokens,index + 1,
            braces + if (opening(token)) 1 else if (closing(token)) -1 else 0,environments)
    }
}
pub fn math_matrix_items(tokens, index = 0, items = [], column = 0, text_columns = false) any^ {
    let boundary = math_matrix_boundary(tokens,index)^;
    if (boundary.issue != null) boundary
    else {
        let parts = slice(tokens,index,boundary.index);
        let cell = if (text_columns and column > 0) math_text_cell(parts)^ else math_list(parts)^;
        if (cell.issue != null) cell
        else if (boundary.kind == "end") {issue:null,items:[*items,*cell.items]}
        else if (boundary.kind == "column")
            math_matrix_items(tokens,boundary.index + 1,[*items,*cell.items,'col_sep'],column + 1,text_columns)
        else {
            let at = math_nonspace(tokens,boundary.index + 1)^;
            let opt = math_optional(tokens,at)^;
            if (opt.issue == "latex-digest-unclosed-optional")
                math_matrix_items(tokens,at,[*items,*cell.items,'row_sep'],0,text_columns)
            else if (opt.issue != null) opt
            else {
                let separator = if (opt.present) <row_sep gap:group_text(opt)> else 'row_sep';
                math_matrix_items(tokens,opt.end,[*items,*cell.items,separator],0,text_columns)
            }
        }
    }
}

fn math_cd_boundary(tokens, index, depth = 0, direction = null) any^ {
    if (index >= len(tokens)) index
    else {
        let token = tokens[index];
        let matches = depth == 0 and token.kind == "char" and
            (if (direction == null) token.value == "@" and index + 1 < len(tokens) else token.value == direction);
        let row = direction == null and depth == 0 and control(token,"\\");
        if (matches or row) index
        else math_cd_boundary(tokens,index + 1,depth + if (opening(token)) 1 else if (closing(token)) -1 else 0,direction)
    }
}
fn math_cd_label(tokens,index,direction) any^ {
    let end = math_cd_boundary(tokens,index,0,direction)^;
    let body = math_list(slice(tokens,index,end))^;
    if (body.issue != null) body
    else {issue:null,index:if (end < len(tokens)) end + 1 else end,
        value:<group *math_content(body.items)^>}
}
fn math_cd_items(tokens,index = 0,items = [],vertical_cell = false) any^ {
    let at = math_nonspace(tokens,index)^;
    if (at >= len(tokens)) {issue:null,items:items}
    else if (control(tokens[at],"\\")) math_cd_items(tokens,at + 1,[*items,'row_sep'],false)
    else if (tokens[at].kind == "char" and tokens[at].value == "@" and at + 1 < len(tokens)) {
        let direction = tokens[at + 1].value;
        let vertical = contains(["A", "V", "|"],direction);
        let labeled = contains(["<", ">", "A", "V"],direction);
        let upper = if (labeled) math_cd_label(tokens,at + 2,direction)^ else {issue:null,index:at + 2};
        let lower = if (upper.issue != null) upper else if (labeled) math_cd_label(tokens,upper.index,direction)^
            else {issue:null,index:upper.index};
        if (lower.issue != null) lower
        else {
            let final_token = tokens[lower.index - 1];
            let first = tokens[at];
            let raw = if (first.output_text == null or first.output_start == null or final_token.output_end == null) null
                else utf8.decode(slice(mapped_bytes(first)^,first.output_start,final_token.output_end))^;
            if (raw == null) unsupported(at,"CD arrow source mapping")
            else {
                let arrow = <cd_arrow direction:direction, *:if (labeled) {upper:upper.value,lower:lower.value} else {}, source:raw>;
                let before = if (not vertical or vertical_cell) ['col_sep'] else [];
                let second = if (vertical and vertical_cell) ['col_sep'] else [];
                let after = if (vertical) [] else ['col_sep'];
                math_cd_items(tokens,lower.index,[*items,*before,*second,arrow,*after],vertical)
            }
        }
    }
    else {
        let end = math_cd_boundary(tokens,at)^;
        let cell = math_list(slice(tokens,at,end))^;
        if (cell.issue != null) cell else math_cd_items(tokens,end,[*items,*cell.items],vertical_cell)
    }
}

// Text arguments retain nested groups and math switches instead of parsing all
// of their contents as math atoms.
fn math_text_items(tokens, index = 0, items = [], text = "") any^ {
    if (index >= len(tokens)) {issue:null, items:append_text(items, text)}
    else {
        let token = tokens[index];
        if (opening(token)) {
            let group = math_text_argument(tokens, index)^;
            if (group.issue != null) group
            else math_text_items(tokens, group.index, [*append_text(items,text), group.value])
        }
        else if (dollar(token)) {
            let close = math_close(tokens, index + 1, false)^;
            // An unmatched dollar in text is literal, as in the native scanner.
            if (close.issue == "latex-digest-unclosed-math") math_text_items(tokens, index + 1, items, text ++ "$")
            else if (close.issue != null) close
            else {
                let body = math_atoms(slice(tokens, index + 1, close.index))^;
                if (body.issue != null) body
                else math_text_items(tokens, close.end,
                    [*append_text(items,text), <embedded_math *math_content(body.items)^>])
            }
        }
        else if (token.kind == "control") {
            let accents = {["'"]:"acute", ["`"]:"grave", ["^"]:"hat", ["~"]:"tilde", ["="]:"bar",
                ["."]:"dot", ['"']:"ddot", u:"breve", v:"check", H:"doubleacute", r:"mathring", c:"cedilla"};
            let accent = accents[token.value];
            if (accent != null) {
                let arg = math_text_argument(tokens, index + 1)^;
                if (arg.issue != null) arg
                else math_text_items(tokens, arg.index,
                    [*append_text(items,text), <accent cmd:accent, base:arg.value>])
            }
            else if (contains(["$", "%", "#", "&", "_", "{", "}", " ", ","], token.value))
                math_text_items(tokens, index + 1, items, text ++ if (token.value == ",") " " else token.value)
            else {
                let command = math_command(tokens, index)^;
                if (command.issue != null) command
                else math_text_items(tokens, command.index, [*append_text(items,text), command.value])
            }
        }
        else if ((token.kind == "active" or (token.ascii_math == true and token.kind == "char")) and
            token.value == "~") math_text_items(tokens, index + 1, items, text ++ " ")
        else if (token.kind == "char") math_text_items(tokens, index + 1, items, text ++ token.value)
        else unsupported(index, "math text token")
    }
}

// Keep the original bytes while decoding only literal TeX punctuation escapes.
fn math_text_content(bytes, tokens, base, index = 0, cursor = 0, text = "") any^ {
    if (index >= len(tokens)) text ++ utf8.decode(slice(bytes, cursor, len(bytes)))^
    else {
        let token = tokens[index];
        let start = if (token.output_start == null) -1 else token.output_start - base;
        let end = if (token.output_end == null) -1 else token.output_end - base;
        let literal = token.kind == "control" and contains(["$", "%", "#", "&", "_", "{", "}"], token.value) and
            start >= cursor and end <= len(bytes) and end > start and
            utf8.decode(slice(bytes,start,end))^ == "\\" ++ token.value;
        if (literal) math_text_content(bytes,tokens,base,index + 1,end,
            text ++ utf8.decode(slice(bytes,cursor,start))^ ++ token.value)
        else math_text_content(bytes,tokens,base,index + 1,cursor,text)
    }
}

fn math_text_node(name, source, content, items, ascii: bool = false) any^ {
    let nested = any([for (marker in ["\\", "$", "{", "~"]) contains(source, marker)]);
    let raw = if (content != source) {content_raw:source} else {};
    let body = if (nested) {body:<text_group *items>} else {};
    // preserve the native attribute order for AsciiMath serialization.
    let attrs = if (ascii) {*:body,*:raw,content:content} else {content:content,*:raw,*:body};
    <text_command cmd:"\\" ++ name, *:attrs>
}
fn math_text_cell_end(tokens, end) any^ =>
    if (end > 0 and tokens[end - 1].kind == "char" and tokens[end - 1].cat == 10)
        math_text_cell_end(tokens,end - 1) else end
fn math_text_cell(tokens) any^ {
    let start = math_nonspace(tokens,0)^;
    let end = math_text_cell_end(tokens,len(tokens))^;
    if (start >= end) {issue:null,items:[]}
    else {
        let first = tokens[start]; let final_token = tokens[end - 1];
        if (first.output_text == null or first.output_start == null or final_token.output_end == null)
            unsupported(start,"math text cell source mapping")
        else {
            let source = utf8.decode(slice(mapped_bytes(first)^,first.output_start,final_token.output_end))^;
            let parts = slice(tokens,start,end);
            let body = math_text_items(parts)^;
            if (body.issue != null) body
            else {
                let content = math_text_content(binary(source)^,parts,first.output_start)^;
                {issue:null,items:[math_text_node("text",source,content,body.items,first.ascii_math == true)^]}
            }
        }
    }
}

// the legacy math reader recovers raw braced arguments through the current list's end.
fn math_ascii_raw_group(tokens, index) any^ {
    let at = math_nonspace(tokens,index)^;
    if (at >= len(tokens)) {issue:null,index:at,source:"",tokens:[],start:0}
    else {
        let first = tokens[at];
        let grouped = if (opening(first)) read_group(tokens,at)^ else null;
        if (grouped != null and grouped.issue != null) grouped
        else {
            let start = first.output_start + 1;
            let end = if (grouped == null or grouped.recovered == true)
                tokens[len(tokens) - 1].output_end else tokens[grouped.end - 1].output_start;
            if (first.output_text == null or start == null or end == null or end < start)
                unsupported(at,"math raw group source mapping")
            else {
                let source = utf8.decode(slice(mapped_bytes(first)^,start,end))^;
                let inner = if (grouped != null) grouped.tokens else {
                    let anchor={output_text:first.output_text,output_bytes:first.output_bytes,
                        output_segments:first.output_segments};
                    [for (part in math_relex_output(source,anchor,start,true,true,true)^) {*:part,ascii_math:true}]
                };
                {issue:null,index:if(grouped == null) len(tokens) else grouped.end,
                    source:source,tokens:inner,start:start}
            }
        }
    }
}

fn math_ascii_text_command(tokens, index, name) any^ {
    let raw = math_ascii_raw_group(tokens,index)^;
    if (raw.issue != null) raw
    else {
        let body = math_text_items(raw.tokens)^;
        if (body.issue != null) body
        else {
            let content = math_text_content(binary(raw.source)^,raw.tokens,raw.start)^;
            {issue:null,index:raw.index,value:math_text_node(name,raw.source,content,body.items,true)^}
        }
    }
}

fn math_text_argument(tokens, index) any^ {
    let at = math_nonspace(tokens, index)^;
    if (at >= len(tokens) and len(tokens) > 0 and tokens[0].ascii_math == true)
        {issue:null,index:at,value:<raw_math_text value:"">}
    else if (at >= len(tokens)) unsupported(at, "math text argument")
    else if (opening(tokens[at])) {
        let group = read_group(tokens, at)^;
        if (group.issue == "latex-digest-unclosed-group" or group.recovered == true) {
            // Native math preserves the remaining text of an unfinished argument.
            let first = tokens[at];
            let final_token = tokens[len(tokens) - 1];
            let inner = slice(tokens, at + 1, len(tokens));
            let source = if (first.output_text == null or first.output_end == null or final_token.output_end == null)
                null else utf8.decode(slice(mapped_bytes(first)^,first.output_end,final_token.output_end))^;
            let body = math_text_items(inner)^;
            if (body.issue != null) body
            else if (source == null) unsupported(at, "math text source mapping")
            else {issue:null, index:len(tokens), source:source, items:body.items,
                content:math_text_content(binary(source)^,inner,first.output_end)^,
                value:<text_group source:source, *body.items>}
        }
        else if (group.issue != null) group
        else {
            let source = output_between(tokens[at], tokens[group.end - 1])^;
            let body = math_text_items(group.tokens)^;
            if (body.issue != null) body
            else if (source == null) unsupported(at, "math text source mapping")
            else {issue:null, index:group.end, source:source, items:body.items,
                content:math_text_content(binary(source)^, group.tokens, tokens[at].output_end)^,
                value:<text_group source:source, *body.items>}
        }
    }
    else if (tokens[at].kind == "control") math_command(tokens, at)
    else {issue:null, index:at + 1, value:<raw_math_text value:tokens[at].value>}
}

// adjacent escaped punctuation is represented as one native math atom.
fn math_escaped_run(tokens, index, previous, text) any^ {
    if (index >= len(tokens)) {issue: null, index: index, text: text}
    else {
        let token = tokens[index];
        let member = token.kind == "control" and contains(["{", "}", "[", "]", "(", ")", "$", "%", "#", "&"], token.value);
        let mapped = math_positioned(token) and math_positioned(previous);
        if (not member) {issue: null, index: index, text: text}
        else if (not mapped) unsupported(index, "math escaped symbol source mapping")
        else if (not math_adjacent(previous, token)) {issue: null, index: index, text: text}
        else math_escaped_run(tokens, index + 1, token, text ++ token.value)
    }
}

// Both document and standalone math recognize these environment names.
pub fn common_math_environment(name) any^ {
    let base=tex_reader.math_environment_base(name)^;
    tex_reader.math_environment_name(name)^ and not contains(["equation","eqnarray","align","multline"],base) and
        (not ends_with(name,"*") or not contains(["array","aligned","split","IEEEeqnarray","smallmatrix"],base))
}
fn standalone_math_environment(name) any^ => common_math_environment(name)^ or contains([
    "Bmatrix", "Bmatrix*", "rcases", "dcases", "alignedat", "align", "align*", "gathered",
    "equation", "equation*", "subarray", "CD", "psmallmatrix", "psmallmatrix*",
    "bsmallmatrix", "bsmallmatrix*", "Bsmallmatrix", "Bsmallmatrix*", "vsmallmatrix", "vsmallmatrix*",
    "Vsmallmatrix", "Vsmallmatrix*", "drcases", "dcases*", "rcases*", "drcases*",
    "multlined", "lgathered", "rgathered"], name)

// Environment bodies reuse math_atoms so nested groups and scripts keep their AST shapes.
fn math_environment(tokens, index) any^ {
    let at = math_nonspace(tokens, index + 1)^;
    if (at >= len(tokens) or not opening(tokens[at])) {issue:null, index:at, value:null}
    else {
        let name_group = read_group(tokens, at)^;
        if (name_group.issue != null or not plain_group(name_group)) unsupported(at, "math environment name")
        else {
            let env = group_text(name_group);
            if (not standalone_math_environment(env)^)
                {issue:null, index:name_group.end, value:<ignored_begin name:env>}
            else {
                let header_at = math_nonspace(tokens, name_group.end)^;
                let pairs = contains(["alignedat", "alignat", "alignat*"], env);
                let columns = contains(["array", "subarray"], env);
                let aligned = (ends_with(env, "*") or false) and (contains(env, "matrix") or false);
                let arg = if ((pairs or columns) and header_at < len(tokens) and opening(tokens[header_at]))
                    read_group(tokens, header_at)^ else null;
                let opt = if (aligned and arg == null) math_optional(tokens, header_at)^ else null;
                if ((arg != null and arg.issue != null) or (opt != null and opt.issue != null))
                    unsupported(header_at, "math environment header")
                else {
                    let begin = if (arg != null) arg.end else if (opt != null and opt.present) opt.end else header_at;
                    let finish = math_environment_end(tokens, begin, env, 0, false)^;
                    if (finish.issue != null) finish
                    else {
                        let text_columns = len(env) > 6 and ends_with(env,"cases*");
                        let body_tokens = slice(tokens, begin, finish.index);
                        let body = if (env == "CD") math_cd_items(body_tokens)^
                            else math_matrix_items(body_tokens,0,[],0,text_columns)^;
                        if (body.issue != null) body
                        else {
                            let attrs = if (arg != null and pairs) {pairs:group_text(arg)}
                                else if (arg != null and columns) {columns:group_text(arg)}
                                else if (opt != null and opt.present) {alignment:group_text(opt)}
                                else {};
                            {issue:null, index:finish.end,
                                value:<environment name:env, *:attrs, body:<env_body *math_content(body.items)^>>}
                        }
                    }
                }
            }
        }
    }
}

fn math_infix_command(name) => contains(["over", "atop", "above", "choose", "brace", "brack"], name)
// these native special forms must not be mistaken for generic tex commands.
fn math_unported_special(name) => math_infix_command(name) or
    name == "middle"

fn math_skip_output(tokens, index, end) any^ =>
    if (index < len(tokens) and tokens[index].output_start < end)
        math_skip_output(tokens,index + 1,end) else index

// asciimath keeps an unterminated verbatim argument as a literal text span.
fn math_ascii_verbatim(tokens, index) any^ {
    let token = tokens[index];
    let bytes = mapped_bytes(token)^;
    let end = tokens[len(tokens) - 1].output_end;
    let start = token.output_end;
    let starred = start < end and bytes[start] == 42;
    let delimiter_at = start + if (starred) 1 else 0;
    let delimiter = if (delimiter_at < end) utf8.decode(slice(bytes,delimiter_at,delimiter_at + 1))^ else chr(0);
    let content_at = if (delimiter_at < end) delimiter_at + 1 else end;
    let remaining = utf8.decode(slice(bytes,content_at,end))^;
    let closing = if (delimiter_at < end) index_of(remaining,delimiter) else null;
    let value = if (closing == null) remaining else slice(remaining,0,closing) or "";
    let after = if (closing == null) end else content_at + len(binary(value)^) + 1;
    {issue:null,index:math_skip_output(tokens,index + 1,after)^,
        value:<verbatim value:value,starred:starred,delimiter:delimiter>}
}

fn math_command(tokens, index) any^ {
    let name = tokens[index].value;
    if (tokens[index].raw_group_kind != null) math_raw_command(tokens,index)
    else if (name == " " or name == "\t" or name == "\n") {issue:null, index:index + 1, value:" "}
    else if (contains(["{", "}", "[", "]", "(", ")", "$", "%", "#", "&", "_"], name)) {
        let token = tokens[index];
        let parsed = if (not math_positioned(token)) unsupported(index, "math escaped symbol source mapping")
            else if (name == "_") {issue: null, index: index + 1, text: name}
            else math_escaped_run(tokens, index + 1, token, name)^;
        if (parsed.issue != null) parsed
        else {issue: null, index: parsed.index, value: <escaped_symbol value: parsed.text>}
    }
    else if (name == "\\" or name == "cr")
        {issue: null, index: index + 1, value: 'row_sep'}
    else if (contains([",", ":", ";", "!", "quad", "qquad"], name))
        {issue: null, index: index + 1, value: <space_command value:"\\" ++ name>}
    else if (contains(["hspace", "vspace", "hskip", "vskip", "kern", "mkern"], name)) {
        let at = math_nonspace(tokens,index + 1)^;
        let dimension = if (at >= len(tokens)) {issue:null,index:at,value:null}
            else math_dimension_argument(tokens,at)^;
        if (dimension.issue != null) dimension
        else {issue:null,index:dimension.index,value:<space_command cmd:"\\" ++ name,
            *:if (dimension.value == null) {} else {value:dimension.value}>}
    }
    else if (name == "limits" or name == "nolimits")
        {issue: null, index: index + 1, value: symbol(name)}
    else if (name == "begin") math_environment(tokens, index)
    else if (name == "end") {issue:null, index:index + 1, value:<malformed_end>}
    else if (contains(["nonumber", "notag", "nobreak", "allowbreak", "newline"], name))
        {issue:null,index:index + 1,value:<layout_control cmd:"\\" ++ name>}
    else if (name == "hline" or name == "hdashline")
        {issue:null,index:index + 1,value:<array_rule cmd:"\\" ++ name>}
    else if (name == "Set" or name == "Braket") {
        let body = math_script_arg(tokens,index + 1)^;
        if (body.issue != null) body
        else {issue:null,index:body.index,value:<delimiter_group
            left:if (name == "Set") "\\{" else "\\langle",
            right:if (name == "Set") "\\}" else "\\rangle", body:body.value>}
    }
    else if (name == "verb") {
        let parsed = verb_element(tokens[index], index, false)^;
        if (parsed.issue != null and tokens[index].ascii_math == true) math_ascii_verbatim(tokens,index)^
        else if (parsed.issue != null) parsed
        else {
            let raw = binary(parsed.node.raw_source)^;
            let starred = parsed.node.starred == true;
            let delimiter = if (starred) 6 else 5;
            let value = utf8.decode(slice(raw, delimiter + 1, len(raw) - 1))^;
            let separator = utf8.decode(slice(raw, delimiter, delimiter + 1))^;
            {issue:null, index:index + 1, value:<verbatim value:value, starred:starred, delimiter:separator>}
        }
    }
    else if (name == "tag") {
        let star = index + 1 < len(tokens) and tokens[index + 1].kind == "char" and
            tokens[index + 1].value == "*" and math_adjacent(tokens[index], tokens[index + 1]);
        let arg = math_text_argument(tokens, index + if (star) 2 else 1)^;
        if (arg.issue != null) arg
        else {issue:null, index:arg.index, value:<equation_tag starred:star, body:arg.value>}
    }
    else if (name == "ce" or name == "pu") {
        let source = if (tokens[index].ascii_math == true) {
            let raw = math_ascii_raw_group(tokens,index + 1)^;
            {*:raw,value:raw.source}
        } else math_dimension_argument(tokens,index + 1)^;
        if (source.issue != null) source
        else {issue:null,index:source.index,value:<chemistry cmd:"\\" ++ name,source:source.value>}
    }
    else if (tex_reader.math_text_command(name)) {
        let arg = if (tokens[index].ascii_math == true)
            math_ascii_text_command(tokens,index + 1,name)^ else math_text_argument(tokens, index + 1)^;
        if (arg.issue != null) arg
        else if (tokens[index].ascii_math == true) arg
        else if (arg.source == null) unsupported(index, "math text command argument")
        else {
            {issue:null, index:arg.index, value:math_text_node(name,arg.source,arg.content,arg.items)^}
        }
    }
    else if (contains(["rm", "it", "bf", "sf", "tt", "cal"], name))
        {issue:null, index:index + 1, value:<font_switch cmd:"\\" ++ name>}
    else if (name == "raisebox" or name == "reflectbox") {
        let offset = if (name == "raisebox" and tokens[index].ascii_math == true) {
            let at = math_nonspace(tokens,index + 1)^;
            let dimension = if (at >= len(tokens)) {issue:null,index:at,value:null}
                else math_dimension_argument(tokens,at)^;
            {*:dimension,source:dimension.value}
        } else if (name == "raisebox") math_text_argument(tokens, index + 1)^
            else {issue:null, index:index + 1};
        if (offset.issue != null) offset
        else if (name == "raisebox" and offset.source == null and tokens[index].ascii_math != true)
            unsupported(index, "raisebox dimension")
        else {
            let first = if (name == "raisebox") math_optional(tokens, math_nonspace(tokens, offset.index)^)^
                else {issue:null, present:false, end:offset.index};
            let second = if (first.issue == null and first.present)
                math_optional(tokens, math_nonspace(tokens, first.end)^)^ else {issue:null, present:false, end:offset.index};
            let body = if (first.issue != null) first else if (second.issue != null) second
                else math_text_argument(tokens, second.end)^;
            if (body.issue != null) body
            else {issue:null, index:body.index, value:<box_transform cmd:"\\" ++ name,
                *:if (name == "raisebox") {raise:offset.source} else {},
                *:if (first.present) {height:group_text(first)} else {},
                *:if (second.present) {depth:group_text(second)} else {}, body:body.value>}
        }
    }
    else if (contains(["mathreflectbox", "cancel", "bcancel", "xcancel", "cancelto", "sout", "pmb", "phase",
            "angl", "anglk", "angln", "anglr"], name)) {
        let label = if (name == "cancelto") math_script_arg(tokens,index + 1)^
            else {issue:null,index:index + 1};
        let angle_suffix = len(name) == 5 and starts_with(name,"angl");
        let body = if (label.issue != null) label else if (angle_suffix)
            {issue:null,index:label.index,value:slice(name,4,5)} else math_script_arg(tokens,label.index)^;
        if (body.issue != null) body
        else {issue:null,index:body.index,value:<box_transform cmd:if (angle_suffix) "\\angl" else "\\" ++ name,
            *:if (name == "cancelto") {value:label.value} else {},body:body.value>}
    }
    else if (contains(["phantom", "hphantom", "vphantom", "smash"], name)) {
        let at = math_nonspace(tokens, index + 1)^;
        let opt = if (name == "smash") math_optional(tokens, at)^ else {issue:null, present:false, end:at};
        if (opt.issue != null) opt
        else {
            let arg = math_script_arg(tokens, opt.end)^;
            if (arg.issue != null) arg
            else {issue:null, index:arg.index, value:<phantom_command cmd:"\\" ++ name,
                *:if (opt.present) {options:<brack_group group_text(opt)>} else {}, content:arg.value>}
        }
    }
    else if (contains(["bbox", "boxed", "fbox", "llap", "rlap", "clap", "mathllap", "mathrlap", "mathclap"], name)) {
        let at = math_nonspace(tokens,index + 1)^;
        let opt = if (name == "bbox") math_optional(tokens,at)^ else {issue:null,present:false,end:at};
        let at_content = math_nonspace(tokens,opt.end)^;
        let content = if (opt.issue != null) opt else if (at_content >= len(tokens))
            {issue:null,index:at_content,value:null} else math_script_arg(tokens,at_content)^;
        if (content.issue != null) content
        else {issue:null,index:content.index,value:<box_command cmd:"\\" ++ name,
            *:if (opt.present) {options:<brack_group group_text(opt)>,options_raw:group_text(opt)} else {},
            *:if (content.value == null) {} else {content:content.value}>}
    }
    else if (contains(["color", "textcolor", "colorbox"], name)) {
        let opt = math_optional(tokens,math_nonspace(tokens,index + 1)^)^;
        let at = if (opt.issue == null) math_nonspace(tokens,opt.end)^ else index;
        let raw = if (opt.issue != null) opt else if (at < len(tokens) and opening(tokens[at]))
            math_dimension_argument(tokens,at)^ else {issue:null,value:null};
        let color = if (raw.issue != null) raw else math_script_arg(tokens,at)^;
        let body = if (color.issue != null) color else if (name == "color") {issue:null,index:color.index}
            else if (name == "colorbox") math_text_argument(tokens,color.index)^
            else math_script_arg(tokens,color.index)^;
        if (body.issue != null) body
        else {
            let attrs = {cmd:"\\" ++ name, color:color.value,
                *:if (raw.value != null) {color_raw:raw.value} else {},
                *:if (opt.present) {options:<brack_group group_text(opt)>} else {},
                *:if (name == "color") {} else {content:body.value}};
            {issue:null,index:body.index,value:if (name == "color") <color_switch *:attrs> else <color_command *:attrs>}
        }
    }
    else if (name == "fcolorbox") {
        let border = if (tokens[index].ascii_math == true) {
            let raw = math_ascii_raw_group(tokens,index + 1)^; {*:raw,value:raw.source}
        } else math_dimension_argument(tokens,index + 1)^;
        let background = if (border.issue != null) border else if (tokens[index].ascii_math == true) {
            let raw = math_ascii_raw_group(tokens,border.index)^; {*:raw,value:raw.source}
        } else math_dimension_argument(tokens,border.index)^;
        let body = if (background.issue != null) background else math_text_argument(tokens,background.index)^;
        if (body.issue != null) body
        else {issue:null,index:body.index,value:<color_command cmd:"\\fcolorbox",
            border_color:border.value,color_raw:background.value,content:body.value>}
    }
    // stackrel uses the same native AST command as overset.
    else if (contains(["overset", "underset", "stackrel"], name)) {
        let args = math_arguments(tokens, index + 1, 2)^;
        if (args.issue != null) args
        else {issue: null, index: args.index, value: <overunder_command
            cmd: if (name == "stackrel") "\\overset" else "\\" ++ name,
            annotation: args.items[0], base: args.items[1]>}
    }
    else if (name == "substack") {
        let at = math_nonspace(tokens,index + 1)^;
        let group = if (tokens[index].ascii_math == true) math_ascii_raw_group(tokens,at)^
            else read_group(tokens,at)^;
        if (group.issue != null) group
        else {
            let body = math_matrix_items(group.tokens)^;
            if (body.issue != null) body
            else {issue:null,index:if(group.index == null) group.end else group.index,
                value:<environment name:"subarray",columns:"c",body:<env_body *math_content(body.items)^>>}
        }
    }
    else if (contains(["frac", "dfrac", "tfrac", "cfrac", "binom", "dbinom", "tbinom"], name)) {
        let at = math_nonspace(tokens,index + 1)^;
        let opt = if (name == "cfrac") math_optional(tokens,at)^ else {issue:null, present:false, end:at};
        let args = if (opt.issue != null) opt else math_arguments(tokens, opt.end, 2)^;
        if (args.issue != null) args
        else {
            // Both forms share the renderer's numerator and denominator contract.
            let value = if (contains(["binom", "dbinom", "tbinom"], name))
                <binomial cmd:"\\" ++ name, numer:args.items[0], denom:args.items[1]>
                else <fraction cmd:"\\" ++ name, *:if (opt.present) {options:<brack_group group_text(opt)>} else {},
                    numer:args.items[0], denom:args.items[1]>;
            {issue:null, index:args.index, value:value}
        }
    }
    else if (name == "nicefrac" or name == "sfrac") {
        let options = math_optional(tokens,math_nonspace(tokens,index + 1)^)^;
        let numer = if (options.issue != null) options else math_script_arg(tokens,options.end)^;
        let separator = if (numer.issue != null) numer else math_optional(tokens,math_nonspace(tokens,numer.index)^)^;
        let sep = if (separator.issue != null or not separator.present) separator else math_atoms(separator.tokens)^;
        let denom = if (sep.issue != null) sep else math_script_arg(tokens,separator.end)^;
        if (denom.issue != null) denom
        else {issue:null,index:denom.index,value:<fraction cmd:"\\" ++ name,numer:numer.value,denom:denom.value,
            *:if (separator.present) {separator:<brack_group *math_content(sep.items)^>} else {}>}
    }
    else if (name == "genfrac") {
        let left = math_delimiter_token(tokens, index + 1, true)^;
        let right = if (left.issue != null) left else math_delimiter_token(tokens, left.index, true)^;
        let thickness = if (right.issue != null) right else math_dimension_argument(tokens, right.index)^;
        let style = if (thickness.issue != null) thickness else math_dimension_argument(tokens, thickness.index)^;
        let args = if (style.issue != null) style else math_arguments(tokens, style.index, 2)^;
        if (args.issue != null) args
        else {issue:null, index:args.index, value:<genfrac left_delim:left.value, right_delim:right.value,
            thickness:thickness.value, style:style.value, numer:args.items[0], denom:args.items[1]>}
    }
    else if (name == "includegraphics") {
        let at = math_nonspace(tokens,index + 1)^;
        let opt = if (at < len(tokens) and tokens[at].kind == "char" and tokens[at].value == "[")
            {*:read_generic_delimited(tokens,at,"[","]","latex-digest-unclosed-optional")^, present:true}
            else {issue:null, present:false, end:at};
        let next = if (opt.issue == null) math_nonspace(tokens,opt.end)^ else at;
        if (opt.issue != null) opt
        else if (next >= len(tokens) or not opening(tokens[next])) unsupported(index,"includegraphics source")
        else {
            let path = math_dimension_argument(tokens,next)^;
            let options = if (opt.present) output_between(tokens[at],tokens[opt.end - 1])^ else null;
            if (path.issue != null) path
            else if (opt.present and options == null) unsupported(index,"includegraphics options source mapping")
            else {issue:null, index:path.index, value:<image_command cmd:"\\includegraphics", src:path.value,
                *:if (opt.present) {options:options} else {}>}
        }
    }
    else if (contains(["xrightarrow", "xleftarrow", "xleftrightarrow", "xRightarrow", "xLeftarrow",
        "xLeftrightarrow", "xhookrightarrow", "xhookleftarrow", "xtwoheadrightarrow", "xtwoheadleftarrow",
        "xmapsto", "xrightleftharpoons", "xleftrightharpoons", "xrightleftarrows", "xrightequilibrium", "xleftequilibrium"], name)) {
        let opt = math_optional(tokens, math_nonspace(tokens,index + 1)^)^;
        let lower = if (opt.issue != null or not opt.present) opt else math_atoms(opt.tokens)^;
        let upper = if (lower.issue != null) lower else math_script_arg(tokens, opt.end)^;
        if (upper.issue != null) upper
        else {issue:null, index:upper.index, value:<extended_arrow cmd:"\\" ++ name, upper:upper.value,
            *:if (opt.present) {lower:<brack_group *math_content(lower.items)^>} else {}>}
    }
    else if (contains(["bmod", "pmod", "mod", "pod"], name)) {
        let body = if (name == "bmod") {issue:null, index:index + 1} else math_script_arg(tokens, index + 1)^;
        if (body.issue != null) body
        else {issue:null, index:body.index, value:<mod_command cmd:"\\" ++ name,
            *:if (name == "bmod") {} else {body:body.value}>}
    }
    else if (contains(["tiny", "sixptsize", "scriptsize", "footnotesize", "small", "normalsize",
        "large", "Large", "LARGE", "huge", "Huge"], name))
        {issue:null, index:index + 1, value:<size_command cmd:"\\" ++ name>}
    else if (contains(["big", "bigl", "bigr", "bigm", "Big", "Bigl", "Bigr", "Bigm",
        "bigg", "biggl", "biggr", "biggm", "Bigg", "Biggl", "Biggr", "Biggm"], name)) {
        let at = math_nonspace(tokens,index + 1)^;
        let next = if (at < len(tokens)) tokens[at] else null;
        let has_delimiter = next != null and math_has_delimiter(next)^;
        let delimiter = if (has_delimiter) math_delimiter_token(tokens,at,true)^
            else {issue:null,index:at};
        if (delimiter.issue != null) delimiter
        else {issue:null,index:delimiter.index,value:<sized_delimiter size:"\\" ++ name,
            *:if (has_delimiter) {delim:delimiter.value} else {}>}
    }
    // Native math digestion treats the vcenter body as a script argument.
    else if (name == "vcenter") {
        let body = math_script_arg(tokens, index + 1)^;
        if (body.issue != null) body
        else {issue: null, index: body.index, value: <box_transform cmd: "\\vcenter", body: body.value>}
    }
    // atom class commands retain their body and spacing class in the math AST.
    else if (contains(["mathord", "mathop", "mathbin", "mathrel", "mathopen", "mathclose", "mathpunct", "mathinner"], name)) {
        let body = math_script_arg(tokens, index + 1)^;
        if (body.issue != null) body
        else {
            let node = if (name == "mathop") <mathop body: body.value>
                else <math_atom cmd: "\\" ++ name, atom: "m" ++ slice(name, 4, len(name)), body: body.value>;
            {issue: null, index: body.index, value: node}
        }
    }
    else if (name == "mathchoice") {
        let args = math_arguments(tokens, index + 1, 4)^;
        if (args.issue != null) args
        else {issue: null, index: args.index, value: <mathchoice display: args.items[0], text: args.items[1],
            script: args.items[2], scriptscript: args.items[3]>}
    }
    else if (name == "left") math_delimiter_group(tokens, index)
    else if (name == "right") {
        let delimiter = math_delimiter_token(tokens, index + 1, true)^;
        if (delimiter.issue != null) delimiter
        else {issue:null, index:delimiter.index, value:<malformed_right delim:delimiter.value>}
    }
    // style declarations change following math without consuming an argument.
    else if (contains(["displaystyle", "textstyle", "scriptstyle", "scriptscriptstyle"], name))
        {issue: null, index: index + 1, value: <style_command cmd: "\\" ++ name>}
    else if (name == "operatorname") {
        let next = if (index + 1 < len(tokens)) tokens[index + 1] else null;
        let star = next != null and next.kind == "char" and next.value == "*";
        let adjacent = star and math_adjacent(tokens[index], next);
        if (star and not adjacent) unsupported(index, "operatorname star source mapping")
        else {
            let arg = math_script_arg(tokens, index + if (star) 2 else 1)^;
            if (arg.issue != null) arg
            else {issue: null, index: arg.index,
                value: <style_command cmd: "\\operatorname", *:if (star) {limits: true} else {}, arg: arg.value>}
        }
    }
    else if (contains(["mathrm", "mathbf", "boldsymbol", "mathit", "mathsf", "mathsfit",
        "mathtt", "mathcal", "mathbb", "mathfrak", "mathscr", "mathnormal"], name)) {
        let arg = math_script_arg(tokens, index + 1)^;
        if (arg.issue != null) arg
        else {issue: null, index: arg.index, value: <style_command cmd: "\\" ++ name, arg: arg.value>}
    }
    else if (contains(["hat", "bar", "vec", "dot", "ddot", "dddot", "ddddot", "tilde", "acute", "breve", "check", "grave",
        "widehat", "widetilde", "widecheck", "overline", "underline", "underbar", "overbrace", "underbrace", "overbracket",
        "underbracket", "overrightarrow", "Overrightarrow", "underrightarrow", "overleftarrow", "underleftarrow",
        "overleftrightarrow", "underleftrightarrow", "overleftharpoon", "overrightharpoon", "overgroup", "undergroup",
        "overlinesegment", "underlinesegment", "utilde", "mathring"], name)) {
        let at = math_nonspace(tokens, index + 1)^;
        if (at >= len(tokens)) {issue: null, index: at, value: <accent cmd: "\\" ++ name>}
        else {
            let base = math_script_arg(tokens, at)^;
            if (base.issue != null) base
            else {issue: null, index: base.index, value: <accent cmd: "\\" ++ name, base: base.value>}
        }
    }
    else if (name == "ne" or name == "neq")
        {issue: null, index: index + 1, value: <not_overlay target: "=">}
    else if (name == "not") {
        let at = math_nonspace(tokens,index + 1)^;
        // a targetless negation uses the native generic command shape.
        if (at >= len(tokens)) {issue:null, index:at, value:<command name:name>}
        else if (at + 1 < len(tokens) and opening(tokens[at]) and closing(tokens[at + 1]) and
                math_adjacent(tokens[at],tokens[at + 1]))
            {issue:null,index:at + 2,value:<not_empty>}
        else {
            let target = math_script_arg(tokens,at)^;
            if (target.issue != null) target
            else {issue:null,index:target.index,value:<not_overlay target:target.value>}
        }
    }
    else if (name == "sqrt") {
        let at = math_nonspace(tokens, index + 1)^;
        let opt = math_optional(tokens, at)^;
        if (opt.issue != null) opt
        else {
            let degree = if (opt.present) math_atoms(opt.tokens)^ else {issue: null, items: []};
            if (degree.issue != null) degree
            else {
                let body = math_script_arg(tokens, opt.end)^;
                if (body.issue != null) body
                else {
                    let idx = <brack_group *math_content(degree.items)^>;
                    let value = if (opt.present) <radical index: idx, radicand: body.value>
                        else <radical radicand: body.value>;
                    {issue: null, index: body.index, value: value}
                }
            }
        }
    }
    else if (contains(["alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta",
        "iota", "kappa", "lambda", "mu", "nu", "xi", "omicron", "pi", "rho", "sigma", "tau",
        "upsilon", "phi", "chi", "psi", "omega", "Gamma", "Delta", "Theta", "Lambda", "Xi",
        "Pi", "Sigma", "Upsilon", "Phi", "Psi", "Omega", "infty", "partial", "nabla", "cdot",
        "times", "div", "pm", "mp", "leq", "geq", "approx", "equiv", "in", "propto", "subset", "supset",
        "notin", "forall", "exists", "to", "mapsto", "rightarrow", "leftarrow", "leftrightarrow",
        "circ", "ast", "star", "bullet", "oplus", "otimes", "odot", "oslash", "wedge", "vee", "cap", "cup",
        "sqcap", "sqcup", "triangleleft", "triangleright", "wr", "bigcirc", "diamond", "bigtriangleup",
        "bigtriangledown", "boxplus", "boxminus", "boxtimes", "boxdot", "square", "blacksquare", "parallel",
        "perp", "angle", "triangle", "cong", "sim", "simeq", "prec", "succ", "preceq", "succeq", "ll", "gg",
        "asymp", "bowtie", "models", "vdash", "dashv", "top", "bot", "neg", "lnot"], name))
        {issue: null, index: index + 1, value: <symbol_command name: name>}
    else if (contains(["sum", "prod", "coprod", "int", "iint", "iiint", "oint", "intop", "oiint", "oiiint", "lim", "sin", "cos", "tan", "log", "ln", "exp",
        "cot", "sec", "csc", "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "arsinh", "arcosh", "artanh",
        "sech", "csch", "coth", "lg", "max", "min", "arg", "det", "gcd", "lcm", "deg", "dim", "ker", "hom",
        "limsup", "liminf", "sup", "inf"], name))
        {issue: null, index: index + 1, value: <command name: name>}
    else if (math_unported_special(name) and not (tokens[index].ascii_math == true and
            (math_infix_command(name) or name == "middle"))) unsupported(index, "math command " ++ name)
    // Native math preserves unknown commands and their adjacent argument groups.
    else {
        let preserve_raw = contains(["class", "cssId", "htmlData"], name);
        let args = math_generic_arguments(tokens, index + 1, [], if (preserve_raw) [] else null)^;
        if (args.issue != null) args
        else {issue:null, index:args.index, value:<command name:name,
            *:if (len(args.raw_args) > 0) {arg0_raw:args.raw_args[0]} else {},
            *:if (len(args.raw_args) > 1) {arg1_raw:args.raw_args[1]} else {}, *args.items>}
    }
}

// the native math scanner shares punctuation rules between atoms and script arguments.
fn math_punctuation(tokens, index) any^ {
    let token = if (index < len(tokens)) tokens[index] else null;
    if (token == null or token.kind != "char" or len(token.value) != 1 or ord(token.value) >= 128)
        unsupported(index, "math punctuation")
    else {
        let next = if (index + 1 < len(tokens)) tokens[index + 1] else null;
        let adjacent = next != null and next.kind == "char" and math_adjacent(token,next);
        let pair = if (adjacent) token.value ++ next.value else "";
        let joined = contains(["<=", ">=", "!=", "->", ";;"], pair);
        let value = if (token.value == "&") 'col_sep' else if (pair == ";;") 'row_sep'
            else if (contains(["<=", ">=", "!=", "->"], pair)) <relation value:pair>
            else if (contains(["<", ">", "="], token.value)) <relation value:token.value>
            else if (contains(["+", "-", "*", "/"], token.value)) <operator value:token.value>
            else <punctuation value:token.value>;
        {issue:null, index:index + if (joined) 2 else 1, value:value}
    }
}

fn math_script_arg(tokens, index) any^ {
    let at = math_nonspace(tokens, index)^;
    if (at >= len(tokens)) unsupported(at, "math script argument")
    else if (opening(tokens[at])) {
        let group = read_group(tokens, at)^;
        if (group.issue != null) group
        else {
            let contents = math_list(group.tokens)^;
            if (contents.issue != null) contents
            else {issue: null, index: group.end, value: <group *math_content(contents.items)^>}
        }
    }
    else if (tokens[at].ascii_math == true and tokens[at].kind == "char" and tokens[at].value == "(") {
        let group = read_generic_delimited(tokens,at,"(",")","asciimath-unclosed-script")^;
        if (group.issue != null) {issue:null,index:at,value:null}
        else {
            let contents = math_list(group.tokens)^;
            if (contents.issue != null) contents
            else {issue:null,index:group.end,value:<group *math_content(contents.items)^>}
        }
    }
    // asciimath scripts consume a complete primary, unlike tex's single token.
    else if (tokens[at].ascii_math == true) math_primary(tokens,at)
    else if (math_letter(tokens[at]) or math_digit(tokens[at]))
        {issue: null, index: at + 1, value: tokens[at].value}
    // One unbraced argument is one code point, even when its UTF-8 encoding spans bytes.
    else if (math_unicode(tokens[at])^)
        if (math_positioned(tokens[at])) {issue:null, index:at + 1, value:<unicode_text value:tokens[at].value>}
        else unsupported(at, "math unicode source mapping")
    else if (tokens[at].kind == "control") math_command(tokens, at)
    else if (tokens[at].kind == "char" and len(tokens[at].value) == 1 and ord(tokens[at].value) < 128)
        math_punctuation(tokens, at)
    else unsupported(at, "math script argument")
}

// Consecutive primes form one superscript group before a following ^ argument.
fn math_primes(tokens, index, items = []) any^ {
    if (index >= len(tokens) or tokens[index].kind != "char" or tokens[index].value != "'" or
        (len(items) > 0 and not math_adjacent(tokens[index - 1], tokens[index])))
        {index:index, items:items}
    else math_primes(tokens, index + 1, [*items, <symbol_command name:"prime">])
}

fn math_scripts(tokens, index, base, sub = null, sup = null, modifier = null) any^ {
    let at = math_nonspace(tokens, index)^;
    let token = if (at < len(tokens)) tokens[at] else null;
    if (token != null and token.kind == "control" and contains(["limits", "nolimits"], token.value))
        math_scripts(tokens, at + 1, base, sub, sup, token.value)
    else if (token != null and token.kind == "char" and token.value == "'") {
        let primes = math_primes(tokens, at)^;
        let upper = <group *(if (sup == null) primes.items else [sup, *primes.items])>;
        math_scripts(tokens, primes.index, base, sub, upper, modifier)
    }
    else if (token != null and token.kind == "char" and (token.cat == 7 or token.cat == 8)) {
        let superscript = token.cat == 7;
        let arg = math_script_arg(tokens, at + 1)^;
        if (arg.issue != null) arg
        else {
            // native accumulates superscripts and replaces an earlier subscript.
            let upper = if (superscript and sup != null) <group *[sup, arg.value]> else arg.value;
            math_scripts(tokens, arg.index, base, if (superscript) sub else arg.value,
                if (superscript) upper else sup, modifier)
        }
    }
    else {
        let extra = if (modifier == null) {} else {modifier:modifier};
        let value = if (sub != null and sup != null) <subsup base: base, sub: sub, sup: sup, *:extra>
            else if (sub != null) <subsup base: base, sub: sub, *:extra>
            else if (sup != null) <subsup base: base, sup: sup, *:extra> else base;
        {issue: null, index: at, value: value}
    }
}

// read the primary separately so braced left-delimiter recovery can reuse it.
fn math_primary(tokens, index) any^ {
    let token = tokens[index];
    if (opening(token)) math_script_arg(tokens, index)^
    else if (token.kind == "char" and contains(["#", "!"], token.value)) {
        let raw = math_raw_run(tokens, index)^;
        if (raw.issue != null) raw
        else {issue:null, index:raw.index, value:<raw_math_text value:raw.text>}
    }
    // native math treats a decimal prefix and an ellipsis differently from a period.
    else if (token.kind == "char" and token.value == ".") {
        let next = if (index + 1 < len(tokens)) tokens[index + 1] else null;
        let third = if (index + 2 < len(tokens)) tokens[index + 2] else null;
        let joined = next != null and math_adjacent(token, next);
        let dots = joined and next.kind == "char" and next.value == "." and third != null and
            third.kind == "char" and third.value == "." and math_adjacent(next, third);
        let decimal_prefix = joined and math_digit(next);
        let numeric = if (decimal_prefix) math_number(tokens, index)^ else null;
        let value = if (decimal_prefix) numeric.text else if (dots) <raw_math_text value: "..."> else <punctuation value: ".">;
        let after = if (decimal_prefix) numeric.index else index + if (dots) 3 else 1;
        {issue:null, index:after, value:value}
    }
    else if (math_unicode(token)^) {
        let run = math_text_run(tokens, index, "unicode")^;
        if (run.issue != null) run
        else {issue:null, index:run.index, value:<unicode_text value:run.text>}
    }
    else if (math_digit(token)) {
        let numeric = math_number(tokens, index)^;
        {issue:null, index:numeric.index, value:numeric.text}
    }
    else if (math_letter(token) and token.ascii_math == true) {
        let run = math_text_run(tokens,index,"word")^;
        if (run.issue != null) run else {issue:null,index:run.index,value:run.text}
    }
    else if (math_letter(token)) {issue:null, index:index + 1, value:token.value}
    else if (token.kind == "control") math_command(tokens, index)^
    else if (token.kind == "char" and len(token.value) == 1 and ord(token.value) < 128)
        math_punctuation(tokens,index)^
    else unsupported(index, "math atom")
}

fn math_atoms(tokens, index = 0, items = []) any^ {
    let at = math_nonspace(tokens,index)^;
    if (at >= len(tokens)) {items:items, issue:null}
    else {
        let atom = math_primary(tokens,at)^;
        if (atom.issue != null) atom
        else if (atom.value == null and tokens[at].ascii_math == true)
            math_atoms(tokens,if (atom.index < len(tokens)) atom.index + 1 else atom.index,items)
        else {
            let scripted = math_scripts(tokens,atom.index,atom.value)^;
            if (scripted.issue != null) scripted else math_atoms(tokens,scripted.index,[*items,scripted.value])
        }
    }
}

// TeX's infix fraction consumes the enclosing math list, not only the next atom.
fn math_infix_index(tokens, index = 0, depth = 0) any^ {
    if (index >= len(tokens)) null
    else {
        let token = tokens[index];
        if (depth == 0 and token.kind == "control" and math_infix_command(token.value)) index
        else math_infix_index(tokens,index + 1,depth + if (opening(token)) 1 else if (closing(token)) -1 else 0)
    }
}

pub fn math_list(tokens) any^ {
    // tex infix fractions have no special meaning in asciimath math lists.
    let at = if (len(tokens) > 0 and tokens[0].ascii_math == true) null else math_infix_index(tokens)^;
    if (at == null) math_atoms(tokens)
    else {
        let name = tokens[at].value;
        let thickness = if (name == "above") math_dimension_argument(tokens,at + 1)^
            else {issue:null, index:at + 1};
        let numer = if (thickness.issue != null) thickness else math_atoms(slice(tokens,0,at))^;
        let denom = if (numer.issue != null) numer else math_atoms(slice(tokens,thickness.index,len(tokens)))^;
        if (denom.issue != null) denom
        else {issue:null, items:[<infix_frac cmd:"\\" ++ name,
            numer:<group *math_content(numer.items)^>,
            *:if (name == "above") {thickness:thickness.value} else {},
            denom:<group *math_content(denom.items)^>>]}
    }
}

// Native math reads standard categories from the verified serialized bytes.
pub fn math_relex_output(source, anchor, offset, native_at = false, verbatim = true, ascii = false) any^ {
    let original=math_source_reader(source);
    let cats=if(native_at or ascii) {*:original.catcodes,'@':11} else original.catcodes;
    // asciimath reads literal characters instead of TeX active/invalid and ^^ categories.
    let reader=if(ascii) {*:original,catcodes:{*:cats,'~':12,[chr(127)]:12},preserve_source:true}
        else if(native_at) {*:original,catcodes:cats} else original;
    let parts=span_tokens(reader,0,len(binary(source)^),[],verbatim,true)^;
    [for(part in parts) {*:part,output_text:anchor.output_text,output_bytes:anchor.output_bytes,
        output_start:offset + part.start,output_end:offset + part.end,output_segments:anchor.output_segments}]
}

pub fn span_tokens(input, offset, limit, tokens = [], verbatim = false, math_lex = false) any^ {
    let read = tex_reader.next(input)^;
    if (read == null or read.token.start >= limit) tokens
    else {
        // Native math ignores blank lines; only an explicit backslash spells a par command.
        let bytes=if(math_lex and control(read.token,"par")) binary(input.source)^ else null;
        let implicit_par=bytes != null and (read.token.start >= len(bytes) or bytes[read.token.start] != 92);
        // A verbatim token owns its delimiter and body, including math metacharacters.
        let raw=if(verbatim and control(read.token,"verb"))
            tex_reader.verb_line(read.reader) ^tex_reader.CaptureError {null} else null;
        let part=if(raw == null) read.token else {*:read.token,end:raw.end,raw_verb:true};
        span_tokens(if(raw == null) read.reader else raw.reader,offset,limit,
            if(implicit_par) tokens else [*tokens,{*:part,start:part.start + offset,end:part.end + offset}],
            verbatim,math_lex)
    }
}

// generic delimited groups can contain nested delimiters, groups and commands.
fn generic_delimited_end(tokens, index, opener, closer, issue, depth = 1) any^ {
    // callers propagate scan failures through the positional parser result.
    if (index >= len(tokens)) {issue: issue, index: index, end: index}
    else {
        let token = tokens[index];
        let next = if (token.kind == "char" and token.value == opener) depth + 1
            else if (token.kind == "char" and token.value == closer) depth - 1 else depth;
        if (next == 0) {issue: null, end: index + 1}
        else generic_delimited_end(tokens, index + 1, opener, closer, issue, next)
    }
}

pub fn read_generic_delimited(tokens, index, opener, closer, issue) any^ {
    let end = generic_delimited_end(tokens, index + 1, opener, closer, issue)^;
    if (end.issue != null) end
    else {
        let inner = slice(tokens, index + 1, end.end - 1);
        let first = tokens[index]; let final_token = tokens[end.end - 1];
        let marked = opener == "(" and first.output_start != null and final_token.output_end != null and
            all([for (token in inner) token.output_start != null and token.output_end != null]);
        {issue: null, end: end.end, tokens: inner,
            start_offset: first.start, end_offset: final_token.end,
            file: first.file, direct: first.direct == true and final_token.direct == true and first.file == final_token.file,
            *:if (marked) {output_text:first.output_text, output_bytes:first.output_bytes, output_segments:first.output_segments,
                output_start:first.output_start, output_end:final_token.output_end} else {}}
    }
}

// a raw echo retains byte positions when every token belongs to that same span.
fn echo_positions_known(tokens, span) any^ {
    let echo = tokens[span.index].echo_span;
    if (echo == null or echo.file == null or echo.start == null or echo.end == null or
            tokens[span.index].reconstruct_text != null or tokens[span.index].echo_count != span.count or
            span.end - span.start != echo.end - echo.start) false
    else all([for (i in span.index to span.index + span.count - 1)
        tokens[i].direct == true and tokens[i].file == echo.file and tokens[i].start != null and tokens[i].end != null and
        tokens[i].start >= echo.start and
        tokens[i].end >= tokens[i].start and tokens[i].end <= echo.end and
        (i == span.index or tokens[i - 1].end <= tokens[i].start)])
}

fn marked_output(token,built,constructor_mode,start=null,end=null) => {*:token,
    *:if(start==null){} else {output_start:start}, *:if(end==null){} else {output_end:end},
    output_text:built.text,output_bytes:built.output_bytes,output_segments:built.segments,output_constructor_mode:constructor_mode}
fn emitted_spelling(token) => if (token.kind == "control") "\\" ++ token.value
    else if (token.kind == "char") token.value else null

// Align tokens with serialized bytes, allowing a printed control-word separator.
fn synthetic_positions(tokens,span,bytes,index,at,positions=[]) any^ {
    if (index >= span.index + span.count) if (at == len(bytes)) positions else null
    else {
        let token=tokens[index]; let spelling=emitted_spelling(token);
        let part=if (spelling == null) null else binary(spelling)^;
        let previous=if (index > span.index) tokens[index - 1] else null;
        let direct=part != null and at + len(part) <= len(bytes) and slice(bytes,at,at + len(part)) == part;
        let separated=not direct and previous != null and previous.kind == "control" and at < len(bytes) and bytes[at] == 32;
        let start=at + if (separated) 1 else 0; let end=start + if (part == null) 0 else len(part);
        if (part == null or end > len(bytes) or slice(bytes,start,end) != part) null
        else synthetic_positions(tokens,span,bytes,index + 1,end,[*positions,{start:start,end:end}])
    }
}
fn mark_output_span(tokens,built,constructor_mode,span) any^ {
    if ((span.source_run == true)^) {
        return [for (i in 0 to span.count - 1)
            marked_output(tokens[span.index + i],built,constructor_mode,span.start + i,span.start + i + 1)]
    }
    return mark_generated_span(tokens,built,constructor_mode,span)
}

fn mark_generated_span(tokens,built,constructor_mode,span) any^ {
    let first=tokens[span.index]; let bytes=if (first.reconstruct_text == null) null else binary(first.reconstruct_text)^;
    let positions=if (bytes == null or first.reconstruct_count != span.count or len(bytes) != span.end - span.start)
        null else synthetic_positions(tokens,span,bytes,span.index,0)^;
    if (span.count == 1) {
        let marked = marked_output(first,built,constructor_mode,span.start,span.end);
        let spelling = emitted_spelling(first);
        // Generated commands enter the native parser only after their spelling is verified.
        let verified = first.emission_mapping == true and first.direct != true and first.emit_origin != null and spelling != null and
            slice(built.output_bytes,span.start,span.end) == binary(spelling)^;
        [if (verified) {*:marked,output_synthetic_verified:true} else marked]
    }
    else if (echo_positions_known(tokens,span)^) [for (i in span.index to span.index + span.count - 1)
        marked_output(tokens[i],built,constructor_mode,span.start + tokens[i].start - first.echo_span.start,
            span.start + tokens[i].end - first.echo_span.start)]
    else if (positions != null) [for (i in span.index to span.index + span.count - 1)
        {*:marked_output(tokens[i],built,constructor_mode,span.start + positions[i - span.index].start,
            span.start + positions[i - span.index].end),output_synthetic_verified:true}]
    else [marked_output(first,built,constructor_mode,span.start),
        *slice(tokens,span.index + 1,span.index + span.count - 1),
        marked_output(tokens[span.index + span.count - 1],built,constructor_mode,null,span.end)]
}
pub fn mark_output_tokens(tokens,built,constructor_mode) any^ {
    let cached = {*:built, output_bytes:binary(built.text)^};
    [for (span in built.token_spans) *mark_output_span(tokens,cached,constructor_mode,span)^]
}

pub fn output_between(left, right) any^ {
    if (left.output_text == null or left.output_end == null or right == null or right.output_start == null or
            right.output_start < left.output_end) null
    else utf8.decode(slice(mapped_bytes(left)^,left.output_end,right.output_start))
}

// Generated environment names are admitted only when their emitted bytes match the token sequence.
pub fn reconstructed_environment(tokens, index, arg) any^ {
    let first = tokens[index];
    let final_token = tokens[arg.end - 1];
    if (first.output_text == null or first.output_start == null or final_token.output_end == null or
        final_token.output_text != first.output_text or final_token.output_end < first.output_start) false
    else utf8.decode(slice(mapped_bytes(first)^, first.output_start, final_token.output_end))^ ==
        "\\" ++ first.value ++ "{" ++ group_text(arg) ++ "}"
}

// comments and escapes can span token boundaries in the emitted source.
pub fn scan_group_bytes(bytes, index, depth, comment, escaped, open_byte = 91, close_byte = 93) any^ {
    if (index >= len(bytes)) {closed:false,offset:index,depth:depth,comment:comment,escaped:escaped}
    else {
        let byte = bytes[index];
        if (comment) scan_group_bytes(bytes,index + 1,depth,byte != 10 and byte != 13,false,open_byte,close_byte)
        else if (escaped) scan_group_bytes(bytes,index + 1,depth,false,false,open_byte,close_byte)
        else if (byte == 92) scan_group_bytes(bytes,index + 1,depth,false,true,open_byte,close_byte)
        else if (byte == 37) scan_group_bytes(bytes,index + 1,depth,true,false,open_byte,close_byte)
        else if (byte == open_byte) scan_group_bytes(bytes,index + 1,depth + 1,false,false,open_byte,close_byte)
        else if (byte == close_byte and depth == 1) {closed:true,offset:index + 1,depth:0,comment:false,escaped:false}
        else scan_group_bytes(bytes,index + 1,depth - if (byte == close_byte) 1 else 0,false,false,open_byte,close_byte)
    }
}

// math environment delimiters can nest without closing the outer environment.
pub fn math_environment_end(tokens, index, name, depth = 0, strict = true) any^ {
    if (index >= len(tokens)) unsupported(index, "unclosed math environment")
    else if (control(tokens[index], "begin") or control(tokens[index], "end")) {
        let group = read_group(tokens, index + 1)^;
        if (group.issue != null or not plain_group(group)) unsupported(index, "math environment delimiter")
        // Reconstructed delimiters are valid when their complete spelling is preserved.
        else if (strict and (tokens[index].direct != true or group.direct != true or tokens[index].file != group.file or
            tokens[index].end != group.start_offset) and not reconstructed_environment(tokens,index,group)^)
            unsupported(index, "math environment delimiter source mapping")
        else if (control(tokens[index], "begin")) math_environment_end(tokens, group.end, name, depth + 1, strict)
        else if (depth > 0) math_environment_end(tokens, group.end, name, depth - 1, strict)
        else if (group_text(group) == name) {issue: null, index: index, end: group.end}
        else unsupported(index, "math environment end")
    }
    else math_environment_end(tokens, index + 1, name, depth, strict)
}

// Definitions and explicit file inputs require expansion before math digestion.
pub fn prepare_math_source(source: string) any^ {
    let anchor={output_text:source,output_bytes:binary(source)^,output_segments:[]};
    let scanned=math_relex_output(source,anchor,0,true,false)^;
    let requires=any([for(token in scanned) token.kind == "control" and contains([
        "def","gdef","edef","xdef","let","newcommand","renewcommand","providecommand",
        "DeclareRobustCommand","NewDocumentCommand","RenewDocumentCommand","ProvideDocumentCommand",
        "DeclareDocumentCommand","input","include"],token.value)]);
    let verbatim=not requires and any([for(token in scanned) control(token,"verb")]);
    {tokens:if(verbatim) math_relex_output(source,anchor,0,true,true)^ else scanned,requires_expansion:requires}
}

// Ordinary standalone formulas reach the shared math digester as source bytes.
pub fn raw_math(prepared: map) Digested^ {
    let atoms=math_list(prepared.tokens)^;
    if(atoms.issue != null) {ast:null,issue:atoms.issue,unsupported:atoms.unsupported}
    else {ast:<math *math_content(atoms.items)^>,issue:null}
}

// The host already checked read authority. Only expansion needs a kernel snapshot.
pub fn try_raw_math(source: string) Digested | null | error {
    let prepared = prepare_math_source(source)^;
    if (prepared.requires_expansion) null else raw_math(prepared)
}

// asciimath uses the same math digester with notation-specific token behavior.
pub fn ascii_math(source: string) Digested^ {
    let bytes = binary(source)^;
    // reject malformed bytes before the code-point reader can discard them.
    if (not utf8.is_valid(bytes)^) {ast:null,issue:"asciimath-invalid-utf8"}
    else {
        let anchor={output_text:source,output_bytes:bytes,output_segments:[]};
        let tokens=math_relex_output(source,anchor,0,true,true,true)^;
        // a trailing escape has no following token; the tex reader otherwise invents an endline.
        let final = if (len(tokens) == 0) null else tokens[len(tokens) - 1];
        let dangling = final != null and final.kind == "control" and final.value == "\r" and
            final.output_start + 1 == len(anchor.output_bytes) and anchor.output_bytes[final.output_start] == 92;
        let end = len(tokens) - if (dangling) 1 else 0;
        raw_math({tokens:[for (token in slice(tokens,0,end)^) {*:token,ascii_math:true}]})^
    }
}

// Reconstruct emitted positions before parsing standalone math: macro output
// can join tokens from different source spans into one native math atom.
pub fn math(expanded: map) Digested^ {
    let built = rebuild.reconstruct(expanded, true)^;
    if (built.issue != null) {ast:null, issue:built.issue}
    else {
        let tokens = mark_output_tokens(expanded.output, built, expanded.constructor_argument_mode)^;
        let atoms = math_list(tokens)^;
        if (atoms.issue != null) {ast:null, issue:atoms.issue, unsupported:atoms.unsupported}
        else {
            let content = math_content(atoms.items)^;
            let diagnostic = if (len(expanded.diagnostic_records) > 0) expanded.diagnostic_records[0].message else null;
            {ast:if (diagnostic == null) <math *content> else <math error:diagnostic, *content>, issue:null}
        }
    }
}
