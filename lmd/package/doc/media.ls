// JSON binary formatting shares the runtime base64 encoder; callers choose a validated media type.
pub fn data_uri(bytes, mime) string^ {
    let encoded = format(bytes,'json')^;
    "data:" ++ mime ++ ";base64," ++ slice(encoded,1,len(encoded)-1)
}

// use the Mark binary reader's base64 codec for data URIs produced by data_uri().
pub fn data_uri_bytes(uri) binary^ {
    let comma = index_of(uri,",");
    if (not starts_with(uri,"data:") or comma < 0 or not ends_with(lower(slice(uri,0,comma)),";base64"))
        raise error("Media: expected a base64 data URI")
    else {
        let bytes = parse("b'\\64" ++ slice(uri,comma+1) ++ "'",'mark') ^ {raise error("Media: invalid base64 payload")};
        if (bytes is binary) bytes else raise error("Media: empty binary data URI")
    }
}

// Shared byte signatures for captured raster resources.
pub fn sniff_image(bytes) any^ => if (slice(bytes,0,8)==b'\x89504E470D0A1A0A') {type:"image/png",ext:"png"}
    else if (slice(bytes,0,3)==b'\xFFD8FF') {type:"image/jpeg",ext:"jpg"}
    else if (slice(bytes,0,4)==binary("GIF8")) {type:"image/gif",ext:"gif"}
    else if (slice(bytes,0,2)==binary("BM")) {type:"image/bmp",ext:"bmp"}
    else if (slice(bytes,0,4) in [b'\x49492A00',b'\x4D4D002A']) {type:"image/tiff",ext:"tiff"} else null
