#!/usr/bin/env python3
"""Prepare the reference city's visible geometry and collision index.

The source hides DC_met race barriers from rendering and probes; its bounding
box still includes them. The index retains all other nondegenerate triangles.
"""
import json
import itertools
import hashlib
import math
import re
import struct
import zlib
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / 'assets' / 'city'
SOURCE = ASSETS / 'metropolis.glb'
GRID = 64.0
HIDDEN = re.compile(r'^DC_met_(?:A|B|C|SA|SB)\d+(?:\.\d+)?_', re.I)
raw = SOURCE.read_bytes()
magic, version, size = struct.unpack_from('<4sII', raw)
if magic != b'glTF' or version != 2 or size != len(raw):
    raise ValueError('invalid GLB')
length, kind = struct.unpack_from('<II', raw, 12)
if kind != 0x4e4f534a:
    raise ValueError('missing GLB JSON')
gltf = json.loads(raw[20:20 + length])
binary_offset = 20 + length + 8
binary = raw[binary_offset:]
surface_materials = json.loads((ASSETS / 'surface-materials.json').read_text())['texture_sha256']
visual_materials = json.loads((ASSETS / 'visual-materials.json').read_text())['texture_sha256']

def texture_digest(image):
    view = gltf['bufferViews'][image['bufferView']]
    start = view.get('byteOffset', 0)
    return hashlib.sha256(binary[start:start + view['byteLength']]).hexdigest()

def surface_kind(primitive):
    material = gltf['materials'][primitive['material']]
    texture = material.get('pbrMetallicRoughness', {}).get('baseColorTexture')
    if texture is None:
        return None
    image = gltf['images'][gltf['textures'][texture['index']]['source']]
    digest = texture_digest(image)
    if digest in surface_materials:
        matched_surfaces.add(digest)
        return surface_materials[digest]['surface']
    return None

def multiply(a, b):
    return [sum(a[k * 4 + row] * b[col * 4 + k] for k in range(4))
            for col in range(4) for row in range(4)]

def point(m, p):
    return [sum(m[k * 4 + row] * p[k] for k in range(3)) + m[12 + row]
            for row in range(3)]

def accessor(index):
    a = gltf['accessors'][index]
    v = gltf['bufferViews'][a['bufferView']]
    if v.get('buffer', 0) != 0 or a.get('sparse'):
        raise ValueError('unsupported source accessor')
    components = {'SCALAR': 1, 'VEC3': 3}[a['type']]
    fmt = {5125: 'I', 5126: 'f'}[a['componentType']]
    step = struct.calcsize('<' + fmt * components)
    stride = v.get('byteStride', step)
    offset = v.get('byteOffset', 0) + a.get('byteOffset', 0)
    return [struct.unpack_from('<' + fmt * components, binary, offset + i * stride)
            for i in range(a['count'])]

identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
triangles = []
vertices = []
hidden = set()
matched_surfaces = set()

def walk(index, parent, visible=True):
    node = gltf['nodes'][index]
    if HIDDEN.match(node.get('name', '')):
        hidden.add(index)
        visible = False
    if any(k in node for k in ('translation', 'rotation', 'scale')):
        raise ValueError('source node uses unsupported TRS')
    transform = multiply(parent, node.get('matrix', identity))
    if 'mesh' in node:
        for primitive in gltf['meshes'][node['mesh']]['primitives']:
            if primitive.get('mode', 4) != 4:
                raise ValueError('source mesh is not triangles')
            local = accessor(primitive['attributes']['POSITION'])
            bounds = [(min(p[i] for p in local), max(p[i] for p in local)) for i in range(3)]
            # Three.js bounds the transformed local box, including hidden objects.
            vertices.extend(point(transform, corner) for corner in itertools.product(*bounds))
            positions = [point(transform, p) for p in local]
            indices = [v[0] for v in accessor(primitive['indices'])]
            if not visible:
                continue
            kind = surface_kind(primitive)
            for i in range(0, len(indices), 3):
                a, b, c = [positions[indices[i + j]] for j in range(3)]
                u, v = [b[j] - a[j] for j in range(3)], [c[j] - a[j] for j in range(3)]
                normal = [u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]]
                magnitude = math.sqrt(sum(q*q for q in normal))
                if magnitude > 1e-8:
                    triangles.append((a, b, c, [q / magnitude for q in normal], kind == 'water'))
    for child in node.get('children', []):
        walk(child, transform, visible)

for root in gltf['scenes'][gltf.get('scene', 0)]['nodes']:
    walk(root, identity)
low = [min(p[i] for p in vertices) for i in range(3)]
high = [max(p[i] for p in vertices) for i in range(3)]
offset = [-(low[0] + high[0]) / 2, -low[1], -(low[2] + high[2]) / 2]
index = {}
prepared = []
if matched_surfaces != set(surface_materials):
    raise ValueError('configured surface texture is missing from the city model')
for a, b, c, n, water in triangles:
    points = [[round(p[i] + offset[i], 4) for i in range(3)] for p in (a, b, c)]
    item = [*points[0], *points[1], *points[2], *[round(q, 6) for q in n], water]
    key = len(prepared)
    prepared.append(item)
    for x in range(math.floor(min(p[0] for p in points) / GRID), math.floor(max(p[0] for p in points) / GRID) + 1):
        for z in range(math.floor(min(p[2] for p in points) / GRID), math.floor(max(p[2] for p in points) / GRID) + 1):
            index.setdefault(f'{x},{z}', []).append(key)

def ground(x, z, expected=None):
    heights = []
    for k in index.get(f'{math.floor(x / GRID)},{math.floor(z / GRID)}', []):
        t = prepared[k]
        if t[12] or t[10] < 0.72:
            continue
        ax, ay, az, bx, by, bz, cx, cy, cz = t[:9]
        d = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz)
        if abs(d) < 1e-10:
            continue
        u = ((bz - cz) * (x - cx) + (cx - bx) * (z - cz)) / d
        v = ((cz - az) * (x - cx) + (ax - cx) * (z - cz)) / d
        if u >= 0 and v >= 0 and u + v <= 1:
            heights.append(u * ay + v * by + (1 - u - v) * cy)
    if not heights:
        return None
    eligible = [y for y in heights if expected is None or y <= expected + 0.45]
    return max(eligible) if eligible else None

def heading_score(x, y, z, heading):
    fx, fz = math.sin(heading), math.cos(heading)
    for f, s in [(0, 0), (2.7 * 0.42, 0), (-2.7 * 0.24, 0), (0, 1.58 * 0.28), (0, -1.58 * 0.28)]:
        if ground(x + fx*f + fz*s, z + fz*f - fx*s, y) is None:
            return -math.inf
    def reach(sign, limit):
        result = 0
        for n in range(1, int(limit / 1.4) + 1):
            distance = n * 1.4
            if ground(x + sign*fx*distance, z + sign*fz*distance, y) is None:
                break
            result = distance
        return result
    return 2 * reach(1, 18) + reach(-1, 8)

best = None
radius_x, radius_z = max((high[0] - low[0]) * 0.16, 10), max((high[2] - low[2]) * 0.16, 10)
for xfrac in [-0.28, -0.18, -0.1, 0, 0.1, 0.18, 0.28]:
    for zfrac in [-0.28, -0.18, -0.1, 0, 0.1, 0.18, 0.28]:
        x, z = radius_x*xfrac, radius_z*zfrac
        y = ground(x, z)
        if y is None:
            continue
        for h in range(24):
            heading = h * math.tau / 24
            score = heading_score(x, y, z, heading) - math.hypot(x, z) * 0.06
            if best is None or score > best[0]:
                best = (score, x, y, z, heading)
if best is None or not math.isfinite(best[0]):
    raise ValueError('reference spawn search found no drivable surface')

# The source lamp atlas includes a full-size halo painted over its pole. Draw a
# larger lamp with a softly feathered, elongated glow at the same UV position.
def streetlamp_png(empty=False):
    width, height, samples = 64, 128, 4
    def segment(x, y, x1, y1, x2, y2, radius):
        dx, dy = x2 - x1, y2 - y1
        t = max(0.0, min(1.0, ((x - x1) * dx + (y - y1) * dy) / (dx*dx + dy*dy)))
        return math.hypot(x - x1 - t*dx, y - y1 - t*dy) <= radius
    def sample(x, y):
        if empty:
            return (0, 0, 0, 0)
        if ((x - 29.5) / 6.3)**2 + ((y - 110.0) / 1.45)**2 <= 1:
            return (255, 242, 205, 255)
        if ((x - 29.5) / 7.8)**2 + ((y - 109.8) / 2.7)**2 <= 1:
            return (103, 107, 102, 255)
        if segment(x, y, 60.8, 0, 60.8, 102.7, 1.3) or segment(x, y, 60.8, 102.7, 32.0, 110.0, 1.2):
            return (60, 63, 62, 255)
        # A smooth, low-opacity wash avoids the source's concentric rings.
        distance = ((x - 29.5) / 10.0)**2 + ((y - 110.0) / 3.5)**2
        return (255, 228, 174, round(42 * math.exp(-0.5 * distance)))
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0)
        for x in range(width):
            pixels = [sample(x + (sx + 0.5) / samples, y + (sy + 0.5) / samples)
                      for sy in range(samples) for sx in range(samples)]
            alpha = sum(p[3] for p in pixels)
            if alpha:
                scanlines.extend([round(sum(p[c] * p[3] for p in pixels) / alpha) for c in range(3)] +
                                 [round(alpha / len(pixels))])
            else:
                scanlines.extend((0, 0, 0, 0))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(bytes(scanlines), 9)) + chunk(b'IEND', b''))

matched_visuals = set()
for image in gltf['images']:
    digest = texture_digest(image)
    if digest not in visual_materials:
        continue
    matched_visuals.add(digest)
    role = visual_materials[digest]['role']
    # The standalone halo has no physical fixture; a transparent texel keeps
    # its mesh and collision data intact without rendering the oversized disc.
    if role == 'streetlamp':
        replacement = streetlamp_png()
    elif role == 'halo':
        replacement = streetlamp_png(empty=True)
    else:
        raise ValueError(f'unknown visual material role: {role}')
    binary += b'\0' * (-len(binary) % 4)
    image['bufferView'] = len(gltf['bufferViews'])
    gltf['bufferViews'].append({'buffer': 0, 'byteOffset': len(binary), 'byteLength': len(replacement)})
    binary += replacement
if matched_visuals != set(visual_materials):
    raise ValueError('configured visual texture is missing from the city model')
gltf['buffers'][0]['byteLength'] = len(binary)

for node in gltf['nodes']:
    if 'children' in node:
        node['children'] = [i for i in node['children'] if i not in hidden]
payload = json.dumps(gltf, separators=(',', ':')).encode()
payload += b' ' * (-len(payload) % 4)
binary += b'\0' * (-len(binary) % 4)
output = struct.pack('<4sII', b'glTF', 2, 28 + len(payload) + len(binary))
output += struct.pack('<II', len(payload), 0x4e4f534a) + payload
output += struct.pack('<II', len(binary), 0x004e4942) + binary
(ASSETS / 'metropolis-drive.glb').write_bytes(output)
(ASSETS / 'metropolis-terrain.json').write_text(json.dumps({
    'grid': GRID, 'offset': offset, 'bounds': [low, high],
    'spawn': {'x': best[1], 'y': best[2], 'z': best[3], 'heading': best[4]},
    'triangles': prepared, 'cells': index,
}, separators=(',', ':')))
print(f'hidden={len(hidden)} triangles={len(prepared)} cells={len(index)} spawn={best[1:]}')
