pub fn snapshot(source: string) any^ {
    let parsed = parse(source, {type:"math", flavor:"ascii"});
    if (parsed is error) "error" else format(parsed, "json")^
}
