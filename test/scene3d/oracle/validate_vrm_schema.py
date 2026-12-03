#!/usr/bin/env python3
"""Validate present VRM extension objects using local, independently pinned schemas.

Requires jsonschema 4.x. Pass checkouts of vrm-c/vrm-specification and
KhronosGroup/glTF; no network access is used while validating.
"""
import argparse
import json
import struct
import sys
import warnings
from pathlib import Path

warnings.filterwarnings("ignore", category=DeprecationWarning)
from jsonschema import Draft7Validator, RefResolver

PROFILES = {
    "VRM": ("0.0", "vrm.schema.json"),
    "VRMC_vrm": ("VRMC_vrm-1.0", "VRMC_vrm.schema.json"),
    "VRMC_vrm_animation": ("VRMC_vrm_animation-1.0", "VRMC_vrm_animation.schema.json"),
    "VRMC_springBone": ("VRMC_springBone-1.0", "VRMC_springBone.schema.json"),
    "VRMC_node_constraint": ("VRMC_node_constraint-1.0", "VRMC_node_constraint.schema.json"),
    "VRMC_materials_mtoon": ("VRMC_materials_mtoon-1.0", "VRMC_materials_mtoon.schema.json"),
    "VRMC_materials_hdr_emissiveMultiplier": ("VRMC_materials_hdr_emissiveMultiplier-1.0", "VRMC_materials_hdr_emissiveMultiplier.json"),
    "VRMC_springBone_extended_collider": ("VRMC_springBone_extended_collider-1.0", "VRMC_springBone_extended_collider.schema.json"),
    "VRMC_springBone_limit": ("VRMC_springBone_limit-1.0", "VRMC_springBone_limit.schema.json"),
}


def validator(spec, gltf, profile):
    directory, name = PROFILES[profile]
    paths = [*(gltf / "specification/2.0/schema").glob("*.schema.json"),
             *(spec / "specification" / directory / "schema").glob("*.json")]
    store = {"https://schemas.local/" + p.name: json.loads(p.read_text()) for p in paths}
    # Some extension schemas inherit a Khronos $id before resolving sibling refs.
    for p in (spec / "specification" / directory / "schema").glob("*.json"):
        store["https://schema.khronos.org/gltf/2.0/specification/" + p.name] = json.loads(p.read_text())
    # MToon's schema uses an older short name for Khronos's texture-info schema.
    texture = store["https://schemas.local/material.textureInfo.schema.json"]
    store["https://schemas.local/textureInfo.schema.json"] = texture
    store["https://schema.khronos.org/gltf/2.0/specification/textureInfo.schema.json"] = texture
    uri = "https://schemas.local/" + name
    schema = store[uri]
    def missing(uri):
        raise ValueError("schema reference is not present locally: " + uri)
    resolver = RefResolver(uri, schema, store=store, handlers={"http": missing, "https": missing})
    return Draft7Validator(schema, resolver=resolver)


def read_glb(path):
    data = path.read_bytes()
    if len(data) < 20 or data[:4] != b"glTF":
        raise ValueError("expected a GLB file")
    version, total, length, kind = struct.unpack_from("<IIII", data, 4)
    if version != 2 or total != len(data) or kind != 0x4e4f534a or 20 + length > total:
        raise ValueError("invalid GLB JSON chunk")
    return json.loads(data[20:20 + length])


def extension_objects(value, location="root"):
    if isinstance(value, dict):
        for key, child in value.items():
            if key == "extensions" and isinstance(child, dict):
                for name, extension in child.items():
                    yield location, name, extension
            yield from extension_objects(child, location + "/" + key)
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from extension_objects(child, f"{location}[{index}]")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vrm-spec", type=Path, required=True)
    parser.add_argument("--gltf-spec", type=Path, required=True)
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()
    validators = {key: validator(args.vrm_spec, args.gltf_spec, key) for key in PROFILES}
    failures = 0
    for path in args.files:
        data = read_glb(path)
        count = 0
        errors = []
        for location, key, value in extension_objects(data):
            if key not in validators:
                continue
            count += 1
            for error in validators[key].iter_errors(value):
                field = "/".join(map(str, error.absolute_path))
                errors.append(f"{location} | {key} | {field} | {error.message}")
        print(f"{path}: {count} known extensions, {len(errors)} schema errors")
        for error in errors:
            print("  " + error)
        if not count:
            print("  no supported VRM extension was found")
            failures += 1
        failures += len(errors)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
