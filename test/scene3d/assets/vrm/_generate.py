#!/usr/bin/env python3
"""Generate a metadata-only VRM envelope fixture; it is not an avatar conformance model."""
import json
import pathlib
import struct

roles = ["hips", "spine", "head", "leftUpperArm", "leftLowerArm", "leftHand",
         "rightUpperArm", "rightLowerArm", "rightHand", "leftUpperLeg",
         "leftLowerLeg", "leftFoot", "rightUpperLeg", "rightLowerLeg", "rightFoot"]
doc = {"asset": {"version": "2.0", "generator": "Lambda fixture"},
       "extensionsUsed": ["VRMC_vrm"],
       "nodes": [{"name": role} for role in roles],
       "extensions": {"VRMC_vrm": {"specVersion": "1.0",
           "meta": {"name": "Example", "authors": ["Lambda"],
                    "licenseUrl": "https://vrm.dev/licenses/1.0/",
                    "avatarPermission": "everyone", "commercialUsage": "corporation",
                    "creditNotation": "unnecessary", "modification": "allowModificationRedistribution",
                    "allowRedistribution": True, "allowExcessivelyViolentUsage": True,
                    "allowExcessivelySexualUsage": True, "allowPoliticalOrReligiousUsage": True,
                    "allowAntisocialOrHateUsage": True},
           "humanoid": {"humanBones": {role: {"node": index} for index, role in enumerate(roles)}},
           "expressions": {"preset": {"happy": {"isBinary": False}}}}}}
raw = json.dumps(doc, separators=(",", ":")).encode()
raw += b" " * (-len(raw) % 4)
container = b"glTF" + struct.pack("<II", 2, 20 + len(raw)) + struct.pack("<I4s", len(raw), b"JSON") + raw
pathlib.Path(__file__).with_name("metadata.vrm").write_bytes(container)
