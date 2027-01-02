// D9.3.4: the loader returns ordinary scene values; playback is owned by Radiant.
import model: .model
import usd: .usd
fn prefixed(value, prefix) => prefix ++ "-" ++ string(value)
// the attributes that name another scene resource by id, and so take the prefix too
let REFERENCES = ["id", "geometry", "material", "texture", "skeleton", *model.MAPS]
// shared with lambda.scene.motion, which compiles a character's body the same way
pub fn rewrite(n, prefix, options) element {
    let kind = name(n)
    let source_attrs = map([for (k, v in n where k is string or k is symbol)
        (string(k), if (contains(REFERENCES, string(k))) prefixed(v, prefix)
            else if (kind == 'keyframe-track' and string(k) == "path") prefixed(v, prefix) else v)])
    // Imported meshes may opt out of casting while continuing to receive scene shadows.
    let attrs = if (kind == 'mesh' and options["cast-shadow"] != null)
        {*: source_attrs, 'cast-shadow': options["cast-shadow"]} else source_attrs
    // `lights: false` drops imported punctual lights so the caller's scene lighting stands alone.
    let children = [for (child in ((content(n)) ^ { [] }) where ((options.lights != false or name(child) != 'light') ^ { false })) rewrite(child, prefix, options)]
    // Lambda tags are static; share attribute/reference traversal across tag constructors.
    if (kind == 'group') <group *: attrs, *children>
    else if (kind == 'lod') <lod *: attrs, *children>
    else if (kind == 'mesh') <mesh *: attrs, *children>
    else if (kind == 'points') <points *: attrs, *children>
    else if (kind == 'sprite') <sprite *: attrs, *children>
    else if (kind == 'line') <line *: attrs, *children>
    else if (kind == 'line-segments') <'line-segments' *: attrs, *children>
    else if (kind == 'resources') <resources *: attrs, *children>
    else if (kind == 'geometry') <geometry *: attrs>
    else if (kind == 'material') <material *: attrs, *children>
    else if (kind == 'texture') <texture *: attrs>
    else if (kind == 'skeleton') <skeleton *: attrs, *children>
    else if (kind == 'bone') <bone *: attrs, *children>
    else if (kind == 'bone-group') <'bone-group' *: attrs, *children>
    else if (kind == 'light') <light *: attrs>
    else if (kind == 'camera') <camera *: attrs>
    else if (kind == 'animation-clip') <'animation-clip' *: attrs,
        autoplay: options.autoplay == true and n.id == options.clip_id, *children>
    else <'keyframe-track' *: attrs>
}
pub fn load(source, options = {}) element^ {
    let prefix = if (options.id == null) "model" else string(options.id)
    let checked_prefix = if (len(prefix) == 0 or len(prefix) > 48 or contains(prefix, "."))
        raise error("scene asset: id must be nonempty, at most 48 characters, and contain no dot")
    let fmt = if (options.format == null) 'auto' else options.format
    let source_format = if (fmt != 'auto') fmt
        else if (source is binary) (
            if (len(source)>=8 and slice(source,0,8)^==binary("PXR-USDC")^) 'usdc' else fmt)
        else if (ends_with(string(source),".usdc")^) 'usdc'
        else if (ends_with(string(source),".usda")^ or ends_with(string(source),".usd")^) 'usd'
        else if (ends_with(string(source),".usdz")^) 'usdz' else fmt
    // captured bytes have no source URL; external resource references cannot resolve against one.
    let raw = if (source_format == 'usdc' or source_format == 'usda' or source_format == 'usdz' or source_format == 'usd') usd.load(source,{*:options,format:source_format,physics:false})^
        else if (source is binary) parse(source, {type: 'scene3d-asset', flavor: source_format})^
        else input(source, {type: 'scene3d-asset', flavor: source_format})^
    let clips = [for (c in ((content(raw)) ^ { [] }) where ((name(c) == 'animation-clip') ^ { false })) c]
    let matches = if (options.clip == null) clips else [for (c in clips where c.id == options.clip or c.label == options.clip) c]
    let checked_clip = if (options.clip != null and len(matches) != 1) raise error("scene asset: clip selection must match exactly one clip")
    let loaded = rewrite(raw, prefix, {*: options, clip_id: matches[0].id});
    <group *: (if (options.transform is map) options.transform else {}), id: prefix, loaded>
}
