#!/usr/bin/env node
// Neutralize the Chevelle's red paint texture while retaining its shading and stripes.
// Run with the Node sharp package available: node prepare_vehicle_paint.cjs input.glb output.glb
const fs = require('fs');
const sharp = require('sharp');

async function main() {
  const [source, destination] = process.argv.slice(2);
  if (!source || !destination) throw Error('expected source and destination GLB paths');
  const file = fs.readFileSync(source);
  if (file.toString('ascii', 0, 4) !== 'glTF' || file.readUInt32LE(4) !== 2 || file.readUInt32LE(8) !== file.length)
    throw Error('invalid GLB');
  const jsonLength = file.readUInt32LE(12);
  const gltf = JSON.parse(file.subarray(20, 20 + jsonLength).toString());
  const binStart = 20 + jsonLength + 8;
  const binary = file.subarray(binStart, binStart + file.readUInt32LE(20 + jsonLength));
  const matches = gltf.materials.filter(material => material.name === 'CarPaint');
  if (matches.length !== 1) throw Error('expected one CarPaint material');
  const texture = gltf.textures[matches[0].pbrMetallicRoughness.baseColorTexture.index];
  const image = gltf.images[texture.source], view = gltf.bufferViews[image.bufferView];
  if (image.mimeType !== 'image/png' || view.buffer !== 0) throw Error('expected an embedded PNG');
  const original = binary.subarray(view.byteOffset || 0, (view.byteOffset || 0) + view.byteLength);
  const decoded = await sharp(original).raw().toBuffer({resolveWithObject: true});
  const pixels = decoded.data, channels = decoded.info.channels;
  if (channels !== 3 && channels !== 4) throw Error('expected RGB or RGBA texture');
  for (let i = 0; i < pixels.length; i += channels) {
    const value = Math.max(pixels[i], pixels[i + 1], pixels[i + 2]);
    pixels[i] = pixels[i + 1] = pixels[i + 2] = value;
  }
  const neutral = await sharp(pixels, {raw: decoded.info}).png().toBuffer();
  const alignedBinary = Buffer.concat([binary, Buffer.alloc((4 - binary.length % 4) % 4)]);
  image.bufferView = gltf.bufferViews.length;
  gltf.bufferViews.push({buffer: 0, byteOffset: alignedBinary.length, byteLength: neutral.length});
  let bin = Buffer.concat([alignedBinary, neutral]);
  gltf.buffers[0].byteLength = bin.length;
  bin = Buffer.concat([bin, Buffer.alloc((4 - bin.length % 4) % 4)]);
  let json = Buffer.from(JSON.stringify(gltf));
  json = Buffer.concat([json, Buffer.alloc((4 - json.length % 4) % 4, 0x20)]);
  const header = Buffer.alloc(12), jsonHeader = Buffer.alloc(8), binHeader = Buffer.alloc(8);
  header.write('glTF'); header.writeUInt32LE(2, 4); header.writeUInt32LE(12 + 8 + json.length + 8 + bin.length, 8);
  jsonHeader.writeUInt32LE(json.length); jsonHeader.write('JSON', 4);
  binHeader.writeUInt32LE(bin.length); binHeader.write('BIN\0', 4);
  fs.writeFileSync(destination, Buffer.concat([header, jsonHeader, json, binHeader, bin]));
}
main().catch(error => { process.stderr.write(`${error.message}\n`); process.exitCode = 1; });
