#!/usr/bin/env python3
"""Build an avatar fixture from the CC0 articulated model and Lambda's GLB exporter."""
import json
import math
import pathlib
import struct
import subprocess
import zlib

def solid_png(rgba):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(b'\x00' + bytes(rgba))) + chunk(b'IEND', b''))

def write_glb_document(path, document, remaining):
    raw = json.dumps(document, separators=(',', ':')).encode()
    raw += b' ' * (-len(raw) % 4)
    header = b'glTF' + struct.pack('<II', 2, 20 + len(raw) + len(remaining))
    path.write_bytes(header + struct.pack('<I4s', len(raw), b'JSON') + raw + remaining)

here = pathlib.Path(__file__).resolve().parent
(here / 'mtoon-shade.png').write_bytes(solid_png([128, 128, 128, 255]))
(here / 'mtoon-shift.png').write_bytes(solid_png([128, 0, 0, 255]))
root = here.parents[3]
source = root / 'test/demo/scene3d/assets/loading/embedded.gltf'
temporary = root / 'temp/glb-vrm/avatar-base.glb'
temporary.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([str(root / 'lambda.exe'), 'convert', str(source), '-t', 'glb', '-o', str(temporary)],
               cwd=root, check=True, stdout=subprocess.DEVNULL)
original = temporary.read_bytes()
json_size, kind = struct.unpack_from('<I4s', original, 12)
if original[:4] != b'glTF' or kind != b'JSON':
    raise ValueError('exporter did not create a GLB JSON chunk')
document = json.loads(original[20:20 + json_size])
nodes = document['nodes']
joints = document['skins'][0]['joints']
roles = {name: next(index for index in joints if nodes[index]['name'] == source_name)
         for name, source_name in [('hips', 'Base'), ('spine', 'Tip')]}
for name, index in roles.items():
    nodes[index]['name'] = name
children = [
    ('head', 'spine', [0, .35, 0]),
    ('leftUpperArm', 'spine', [.2, .2, 0]),
    ('leftLowerArm', 'leftUpperArm', [.3, 0, 0]),
    ('leftHand', 'leftLowerArm', [.25, 0, 0]),
    ('rightUpperArm', 'spine', [-.2, .2, 0]),
    ('rightLowerArm', 'rightUpperArm', [-.3, 0, 0]),
    ('rightHand', 'rightLowerArm', [-.25, 0, 0]),
    ('leftUpperLeg', 'hips', [.1, -.1, 0]),
    ('leftLowerLeg', 'leftUpperLeg', [0, -.4, 0]),
    ('leftFoot', 'leftLowerLeg', [0, -.4, 0]),
    ('rightUpperLeg', 'hips', [-.1, -.1, 0]),
    ('rightLowerLeg', 'rightUpperLeg', [0, -.4, 0]),
    ('rightFoot', 'rightLowerLeg', [0, -.4, 0]),
]
for name, parent, translation in children:
    index = len(nodes)
    roles[name] = index
    nodes.append({'name': name, 'translation': translation})
    nodes[roles[parent]].setdefault('children', []).append(index)
document.setdefault('extensionsUsed', []).append('VRMC_vrm')
document.setdefault('extensions', {})['VRMC_vrm'] = {
    'specVersion': '1.0',
    'meta': {'name': 'Lambda Rig Fixture', 'authors': ['Lambda'],
             'licenseUrl': 'https://vrm.dev/licenses/1.0/', 'avatarPermission': 'everyone',
             'commercialUsage': 'corporation', 'creditNotation': 'unnecessary',
             'modification': 'allowModificationRedistribution', 'allowRedistribution': True,
             'allowExcessivelyViolentUsage': True, 'allowExcessivelySexualUsage': True,
             'allowPoliticalOrReligiousUsage': True, 'allowAntisocialOrHateUsage': True},
    'humanoid': {'humanBones': {role: {'node': index} for role, index in roles.items()}},
    'expressions': {'preset': {
        'happy': {'overrideBlink': 'blend', 'morphTargetBinds': [
            {'node': next(i for i, node in enumerate(nodes) if 'mesh' in node), 'index': 0, 'weight': 0.8}]},
        'blink': {'isBinary': True, 'morphTargetBinds': [
            {'node': next(i for i, node in enumerate(nodes) if 'mesh' in node), 'index': 1, 'weight': 1.0}]},
    }},
}
raw = json.dumps(document, separators=(',', ':')).encode()
raw += b' ' * (-len(raw) % 4)
remaining = original[20 + json_size:]
container = b'glTF' + struct.pack('<II', 2, 20 + len(raw) + len(remaining))
container += struct.pack('<I4s', len(raw), b'JSON') + raw + remaining
(here / 'avatar.vrm').write_bytes(container)

# An unmapped intermediary permits a validated alternate head role in the viewer.
role_avatar = json.loads(json.dumps(document))
role_avatar['extensions']['VRMC_vrm']['lookAt'] = {'type': 'expression'}
head = roles['head']
intermediary = len(role_avatar['nodes'])
spine = role_avatar['nodes'][roles['spine']]
spine['children'] = [intermediary if child == head else child for child in spine['children']]
role_avatar['nodes'].append({'name': 'alternate head', 'children': [head]})
write_glb_document(here / 'avatar-role-edit.vrm', role_avatar, remaining)

# VRM 0.0 is a separate retained format; the role list retains legacy thumb names.
legacy = json.loads(json.dumps(document))
legacy['extensionsUsed'] = [name for name in legacy['extensionsUsed'] if name != 'VRMC_vrm'] + ['VRM']
legacy['extensions'] = {'VRM': {'specVersion': '0.0', 'exporterVersion': 'Lambda fixture',
    'meta': {'title': 'Lambda Legacy Fixture', 'author': 'Lambda', 'licenseName': 'CC0',
        'allowedUserName': 'Everyone', 'violentUssageName': 'Allow', 'sexualUssageName': 'Allow',
        'commercialUssageName': 'Allow'},
    'humanoid': {'humanBones': [{'bone': role, 'node': index} for role, index in roles.items()]},
    'blendShapeMaster': {'blendShapeGroups': [
        {'name': 'Joy', 'presetName': 'joy', 'binds': [{'mesh': next(node['mesh'] for node in nodes if 'mesh' in node), 'index': 0, 'weight': 80}]},
        {'name': 'Blink', 'presetName': 'blink', 'isBinary': True,
         'binds': [{'mesh': next(node['mesh'] for node in nodes if 'mesh' in node), 'index': 1, 'weight': 100}]}]},
    'materialProperties': []}}
legacy_json = json.dumps(legacy, separators=(',', ':')).encode()
legacy_json += b' ' * (-len(legacy_json) % 4)
legacy_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_json) + len(remaining))
legacy_glb += struct.pack('<I4s', len(legacy_json), b'JSON') + legacy_json + remaining
(here / 'avatar-v0.vrm').write_bytes(legacy_glb)

# Legacy expression look-at uses the four named blend-shape presets.
legacy_gaze = json.loads(json.dumps(legacy))
legacy_gaze['extensions']['VRM']['firstPerson'] = {'lookAtTypeName': 'BlendShape'}
for preset in ['lookleft', 'lookright', 'lookup', 'lookdown']:
    legacy_gaze['extensions']['VRM']['blendShapeMaster']['blendShapeGroups'].append({
        'name': preset, 'presetName': preset,
        'binds': [{'mesh': next(node['mesh'] for node in nodes if 'mesh' in node), 'index': 1, 'weight': 100}]})
legacy_gaze_json = json.dumps(legacy_gaze, separators=(',', ':')).encode()
legacy_gaze_json += b' ' * (-len(legacy_gaze_json) % 4)
legacy_gaze_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_gaze_json) + len(remaining))
legacy_gaze_glb += struct.pack('<I4s', len(legacy_gaze_json), b'JSON') + legacy_gaze_json + remaining
(here / 'avatar-v0-gaze.vrm').write_bytes(legacy_gaze_glb)

# Bone look-at uses separate eye nodes and the same legacy degree-map defaults.
legacy_eyes = json.loads(json.dumps(legacy))
left_eye = len(legacy_eyes['nodes'])
right_eye = left_eye + 1
legacy_eyes['nodes'].extend([{'name': 'leftEye', 'translation': [.05, .04, 0]},
                             {'name': 'rightEye', 'translation': [-.05, .04, 0]}])
legacy_eyes['nodes'][roles['head']]['children'] = [left_eye, right_eye]
legacy_eyes['extensions']['VRM']['humanoid']['humanBones'].extend([
    {'bone': 'leftEye', 'node': left_eye}, {'bone': 'rightEye', 'node': right_eye}])
legacy_eyes['extensions']['VRM']['firstPerson'] = {'lookAtTypeName': 'Bone'}
write_glb_document(here / 'avatar-v0-eyes.vrm', legacy_eyes, remaining)
legacy_asymmetric = json.loads(json.dumps(legacy_eyes))
legacy_asymmetric['extensions']['VRM']['firstPerson'].update({
    'lookAtVerticalUp': {'yRange': 20}, 'lookAtVerticalDown': {'yRange': 40}})
write_glb_document(here / 'avatar-v0-eyes-asymmetric.vrm', legacy_asymmetric, remaining)
legacy_curved = json.loads(json.dumps(legacy_asymmetric))
legacy_curved['extensions']['VRM']['firstPerson']['lookAtVerticalDown']['curve'] = [0, 0, 0, 0, 1, 1, 0, 0]
write_glb_document(here / 'avatar-v0-eyes-curved.vrm', legacy_curved, remaining)

# Legacy secondary animation owns a root and its descendants, including terminal tails.
legacy_spring = json.loads(json.dumps(legacy))
spring_root = len(legacy_spring['nodes'])
legacy_spring['nodes'].extend([{'name': 'legacySpringRoot', 'translation': [0, .1, 0], 'children': [spring_root + 1]},
                               {'name': 'legacySpringTip', 'translation': [0, .25, 0]}])
legacy_spring['nodes'][roles['head']]['children'] = [spring_root]
legacy_spring['extensions']['VRM']['secondaryAnimation'] = {'boneGroups': [
    {'bones': [spring_root], 'stiffiness': 1, 'dragForce': .5,
     'gravityDir': {'x': 1, 'y': 0, 'z': 0}, 'gravityPower': 2}]}
legacy_spring_json = json.dumps(legacy_spring, separators=(',', ':')).encode()
legacy_spring_json += b' ' * (-len(legacy_spring_json) % 4)
legacy_spring_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_spring_json) + len(remaining))
legacy_spring_glb += struct.pack('<I4s', len(legacy_spring_json), b'JSON') + legacy_spring_json + remaining
(here / 'avatar-v0-spring.vrm').write_bytes(legacy_spring_glb)

# Legacy MToon properties are projected for viewing while the original extension remains retained.
legacy_toon = json.loads(json.dumps(legacy))
legacy_toon['materials'][0]['name'] = 'legacy-toon'
legacy_toon['extensions']['VRM']['materialProperties'] = [
    {'name': 'legacy-toon', 'shader': 'VRM/MToon',
     'vectorProperties': {'_Color': [1, .5, .25, 1], '_ShadeColor': [.2, .4, .8, 1],
                          '_MainTex': [.25, .1, .5, .5]},
     'floatProperties': {'_ShadeShift': .2, '_ShadeToony': .8, '_CullMode': 0},
     'textureProperties': {'_MainTex': 0, '_ShadeTexture': 0}, 'keywordMap': {}}
] + [{'shader': 'VRM_USE_GLTFSHADER'} for _ in legacy_toon['materials'][1:]]
legacy_toon['extensions']['VRM']['blendShapeMaster']['blendShapeGroups'][0]['materialValues'] = [
    {'materialName': 'legacy-toon', 'propertyName': '_ShadeColor', 'targetValue': [1, 0, 0, 1]},
    {'materialName': 'legacy-toon', 'propertyName': '_MainTex_ST', 'targetValue': [2, .5, .25, .1]}]
legacy_toon_json = json.dumps(legacy_toon, separators=(',', ':')).encode()
legacy_toon_json += b' ' * (-len(legacy_toon_json) % 4)
legacy_toon_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_toon_json) + len(remaining))
legacy_toon_glb += struct.pack('<I4s', len(legacy_toon_json), b'JSON') + legacy_toon_json + remaining
(here / 'avatar-v0-mtoon.vrm').write_bytes(legacy_toon_glb)

# An independent mixed expression drives a shared glTF material and a morph target.
mixed = json.loads(json.dumps(document))
mixed['extensions']['VRMC_vrm']['expressions']['preset']['happy']['materialColorBinds'] = [
    {'material': 1, 'type': 'color', 'targetValue': [1, 0, 0, 1]}]
mixed['extensions']['VRMC_vrm']['expressions']['preset']['happy']['textureTransformBinds'] = [
    {'material': 0, 'scale': [2, .5], 'offset': [.25, .1]}]
mixed_json = json.dumps(mixed, separators=(',', ':')).encode()
mixed_json += b' ' * (-len(mixed_json) % 4)
mixed_glb = b'glTF' + struct.pack('<II', 2, 20 + len(mixed_json) + len(remaining))
mixed_glb += struct.pack('<I4s', len(mixed_json), b'JSON') + mixed_json + remaining
(here / 'avatar-material.vrm').write_bytes(mixed_glb)

# A VRMA uses core animation tracks and versioned humanoid/expression/gaze mappings.
motion = json.loads(json.dumps(document))
motion['extensions'] = {'VRMC_vrm_animation': {
    'specVersion': '1.0', 'humanoid': motion['extensions']['VRMC_vrm']['humanoid'],
    'expressions': {'preset': {'happy': {'node': 5}}}, 'lookAt': {'node': 4}}}
motion['extensionsUsed'] = [name for name in motion['extensionsUsed'] if name != 'VRMC_vrm'] + ['VRMC_vrm_animation']
motion['extensionsRequired'] = ['VRMC_vrm_animation']
motion['animations'][0]['channels'] = motion['animations'][0]['channels'][:3]
motion_json = json.dumps(motion, separators=(',', ':')).encode()
motion_json += b' ' * (-len(motion_json) % 4)
motion_glb = b'glTF' + struct.pack('<II', 2, 20 + len(motion_json) + len(remaining))
motion_glb += struct.pack('<I4s', len(motion_json), b'JSON') + motion_json + remaining
(here / 'avatar-motion.vrma').write_bytes(motion_glb)

# A non-rest first key proves unload restores authored transforms, not the first frame.
nonrest_bin = bytearray(remaining)
nonrest_accessor = motion['accessors'][motion['animations'][0]['samplers'][1]['output']]
nonrest_view = motion['bufferViews'][nonrest_accessor['bufferView']]
nonrest_offset = 8 + nonrest_view.get('byteOffset', 0) + nonrest_accessor.get('byteOffset', 0)
struct.pack_into('<4f', nonrest_bin, nonrest_offset, 0, math.sin(.2), 0, math.cos(.2))
write_glb_document(here / 'avatar-motion-nonrest.vrma', motion, nonrest_bin)

# Yaw and pitch keys test legacy gaze independently of the original roll-only track.
gaze_accessor = motion['accessors'][motion['animations'][0]['samplers'][0]['output']]
gaze_view = motion['bufferViews'][gaze_accessor['bufferView']]
gaze_offset = 8 + gaze_view.get('byteOffset', 0) + gaze_accessor.get('byteOffset', 0)
for axis, filename in ((1, 'avatar-motion-gaze.vrma'), (0, 'avatar-motion-pitch.vrma')):
    gaze_motion_bin = bytearray(remaining)
    for frame, angle in enumerate([0, .4, 0]):
        quaternion = [0, 0, 0, math.cos(angle / 2)]
        quaternion[axis] = math.sin(angle / 2)
        struct.pack_into('<4f', gaze_motion_bin, gaze_offset + frame * 16, *quaternion)
    write_glb_document(here / filename, motion, gaze_motion_bin)

# This clip omits look-at, which the initial VRM 0.x retarget profile rejects.
legacy_motion = json.loads(json.dumps(motion))
legacy_motion['animations'][0]['channels'] = legacy_motion['animations'][0]['channels'][1:]
legacy_motion_json = json.dumps(legacy_motion, separators=(',', ':')).encode()
legacy_motion_json += b' ' * (-len(legacy_motion_json) % 4)
legacy_motion_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_motion_json) + len(remaining))
legacy_motion_glb += struct.pack('<I4s', len(legacy_motion_json), b'JSON') + legacy_motion_json + remaining
(here / 'avatar-motion-v0.vrma').write_bytes(legacy_motion_glb)

# A target with expression look-at can receive the VRMA gaze track.
motion_target = json.loads(json.dumps(document))
motion_target['extensions']['VRMC_vrm']['lookAt'] = {'type': 'expression'}
target_json = json.dumps(motion_target, separators=(',', ':')).encode()
target_json += b' ' * (-len(target_json) % 4)
target_glb = b'glTF' + struct.pack('<II', 2, 20 + len(target_json) + len(remaining))
target_glb += struct.pack('<I4s', len(target_json), b'JSON') + target_json + remaining
(here / 'avatar-motion-target.vrm').write_bytes(target_glb)

# This target checks that a retargeted hips rotation also drives its spine constraint.
constrained = json.loads(json.dumps(motion_target))
constrained['nodes'][3]['extensions'] = {'VRMC_node_constraint': {
    'specVersion': '1.0', 'constraint': {'rotation': {'source': 2}}}}
constrained['extensionsUsed'].append('VRMC_node_constraint')
constrained_json = json.dumps(constrained, separators=(',', ':')).encode()
constrained_json += b' ' * (-len(constrained_json) % 4)
constrained_glb = b'glTF' + struct.pack('<II', 2, 20 + len(constrained_json) + len(remaining))
constrained_glb += struct.pack('<I4s', len(constrained_json), b'JSON') + constrained_json + remaining
(here / 'avatar-motion-constraint.vrm').write_bytes(constrained_glb)

# An unskinned accessory chain exercises fixed-step spring playback from VRMA poses.
spring_target = json.loads(json.dumps(motion_target))
spring_target['nodes'][14]['children'] = [27]
spring_target['nodes'].extend([
    {'name': 'springRoot', 'translation': [0.0, 0.1, 0.0], 'children': [28]},
    {'name': 'springTail', 'translation': [0.0, 0.25, 0.0]}])
spring_target['extensions']['VRMC_springBone'] = {'specVersion': '1.0', 'springs': [
    {'joints': [{'node': 27, 'gravityDir': [1, 0, 0], 'gravityPower': 2}, {'node': 28}]}]}
spring_target['extensionsUsed'].append('VRMC_springBone')
spring_json = json.dumps(spring_target, separators=(',', ':')).encode()
spring_json += b' ' * (-len(spring_json) % 4)
spring_glb = b'glTF' + struct.pack('<II', 2, 20 + len(spring_json) + len(remaining))
spring_glb += struct.pack('<I4s', len(spring_json), b'JSON') + spring_json + remaining
(here / 'avatar-motion-spring.vrm').write_bytes(spring_glb)

# An MToon material uses an unlit fallback but the MToon lighting takes precedence.
toon = json.loads(json.dumps(document))
toon['materials'][0]['extensions'] = {'KHR_materials_unlit': {}, 'VRMC_materials_mtoon': {
    'specVersion': '1.0', 'shadeColorFactor': [0.05, 0.2, 0.8],
    'shadingShiftFactor': 0.1, 'shadingToonyFactor': 0.8}}
for extension in ('KHR_materials_unlit', 'VRMC_materials_mtoon'):
    if extension not in toon['extensionsUsed']:
        toon['extensionsUsed'].append(extension)
write_glb_document(here / 'avatar-mtoon.vrm', toon, remaining)

# The same material uses separate core texture references and transforms for both maps.
toon_maps = json.loads(json.dumps(toon))
toon_spec = toon_maps['materials'][0]['extensions']['VRMC_materials_mtoon']
toon_spec['shadeMultiplyTexture'] = {'index': 0, 'extensions': {'KHR_texture_transform': {'offset': [.25, 0]}}}
toon_spec['shadingShiftTexture'] = {'index': 0, 'scale': .5}
if 'KHR_texture_transform' not in toon_maps['extensionsUsed']:
    toon_maps['extensionsUsed'].append('KHR_texture_transform')
write_glb_document(here / 'avatar-mtoon-texture.vrm', toon_maps, remaining)

# A VRM 1.0 expression changes the retained MToon shade factor.
toon_expression = json.loads(json.dumps(toon_maps))
toon_expression['extensions']['VRMC_vrm']['expressions']['preset']['happy']['materialColorBinds'] = [
    {'material': 0, 'type': 'shadeColor', 'targetValue': [1, 0, 0, 1]}]
write_glb_document(here / 'avatar-mtoon-expression.vrm', toon_expression, remaining)

# A leading standard material verifies that editing uses source material indices.
toon_nonfirst = json.loads(json.dumps(toon_expression))
toon_nonfirst['materials'].insert(0, {'name': 'Unused standard material'})
for mesh in toon_nonfirst['meshes']:
    for primitive in mesh['primitives']:
        if 'material' in primitive:
            primitive['material'] += 1
for group in ('preset', 'custom'):
    for expression in toon_nonfirst['extensions']['VRMC_vrm']['expressions'].get(group, {}).values():
        for binding in expression.get('materialColorBinds', []) + expression.get('textureTransformBinds', []):
            binding['material'] += 1
write_glb_document(here / 'avatar-mtoon-nonfirst.vrm', toon_nonfirst, remaining)

# The same avatar with a source-relative external glTF buffer exercises URL resolution.
bin_size, bin_kind = struct.unpack_from('<I4s', remaining)
if bin_kind != b'BIN\0' or bin_size + 8 != len(remaining):
    raise ValueError('expected a single BIN chunk')
(here / 'avatar-external.bin').write_bytes(remaining[8:])
document['buffers'][0]['uri'] = 'avatar-external.bin'
external_json = json.dumps(document, separators=(',', ':')).encode()
external_json += b' ' * (-len(external_json) % 4)
external = b'glTF' + struct.pack('<II', 2, 20 + len(external_json))
external += struct.pack('<I4s', len(external_json), b'JSON') + external_json
(here / 'avatar-external.vrm').write_bytes(external)

# The legacy envelope shares the same external buffer and embedding policy.
legacy_external = json.loads(json.dumps(legacy))
legacy_external['buffers'][0]['uri'] = 'avatar-external.bin'
legacy_external_json = json.dumps(legacy_external, separators=(',', ':')).encode()
legacy_external_json += b' ' * (-len(legacy_external_json) % 4)
legacy_external_glb = b'glTF' + struct.pack('<II', 2, 20 + len(legacy_external_json))
legacy_external_glb += struct.pack('<I4s', len(legacy_external_json), b'JSON') + legacy_external_json
(here / 'avatar-v0-external.vrm').write_bytes(legacy_external_glb)

# A second variant keeps geometry embedded but moves its PNG image beside the VRM.
del document['buffers'][0]['uri']
image = document['images'][0]
view = document['bufferViews'][image.pop('bufferView')]
image_offset = view.get('byteOffset', 0)
(here / 'avatar-external.png').write_bytes(remaining[8 + image_offset:8 + image_offset + view['byteLength']])
image['uri'] = 'avatar-external.png'
image_json = json.dumps(document, separators=(',', ':')).encode()
image_json += b' ' * (-len(image_json) % 4)
image_glb = b'glTF' + struct.pack('<II', 2, 20 + len(image_json) + len(remaining))
image_glb += struct.pack('<I4s', len(image_json), b'JSON') + image_json + remaining
(here / 'avatar-external-image.vrm').write_bytes(image_glb)

# Bind half of the strip to a head descendant to exercise both mask outcomes.
image.pop('uri')
image['bufferView'] = document['bufferViews'].index(view)
head_joint = len(nodes)
nodes.append({'name': 'head attachment'})
nodes[roles['head']].setdefault('children', []).append(head_joint)
document['skins'][0]['joints'][1] = head_joint
head_json = json.dumps(document, separators=(',', ':')).encode()
head_json += b' ' * (-len(head_json) % 4)
head_glb = b'glTF' + struct.pack('<II', 2, 20 + len(head_json) + len(remaining))
head_glb += struct.pack('<I4s', len(head_json), b'JSON') + head_json + remaining
(here / 'avatar-head-skin.vrm').write_bytes(head_glb)

# All vertices use the head descendant; the first-person mesh must become invisible.
all_head_bin = bytearray(remaining)
primitive = document['meshes'][0]['primitives'][0]
joint_accessor = document['accessors'][primitive['attributes']['JOINTS_0']]
joint_view = document['bufferViews'][joint_accessor['bufferView']]
if joint_accessor['componentType'] != 5123 or joint_accessor['type'] != 'VEC4':
    raise ValueError('unexpected joint accessor format')
start = 8 + joint_view.get('byteOffset', 0) + joint_accessor.get('byteOffset', 0)
stride = joint_view.get('byteStride', 8)
for vertex in range(joint_accessor['count']):
    struct.pack_into('<H', all_head_bin, start + vertex * stride, 1)
all_head = b'glTF' + struct.pack('<II', 2, 20 + len(head_json) + len(all_head_bin))
all_head += struct.pack('<I4s', len(head_json), b'JSON') + head_json + all_head_bin
(here / 'avatar-all-head.vrm').write_bytes(all_head)
