# Blender scene modeling reference

The checked-in oracle was generated with the official Blender 4.5.3 LTS arm64 release, build `67807e1800cc`. Reference generation uses factory startup and headless evaluation. Use the fixture's original inputs and the same version to update the normalized measurements.

```sh
blender --background --factory-startup --python-exit-code 1 \
  --python test/scene3d/oracle/blender/generate_reference.py \
  -- test/scene3d/oracle/blender/reference-4.5.3.json
```

`mesh_boolean_probe.cpp` tests the native boundary separately from Lambda. It exercises UV interpolation, face provenance, closed input validation, moving and touching operands, round bevels through 32 segments, overlap clamping, connected and disconnected edge selections, convex and concave right-angle profiles, rounded oblique convex solids, Boolean-to-bevel stacks with holes, affine bevel UV transfer, triangle draw buffers and ray hits, and error atomicity. The package regressions read the Blender oracle to verify the supported modeling profile end to end. The Boolean lifecycle case compares an unassigned modifier with assigned, reparented, removed and reassigned cutters. The authored-polygon case covers mixed winding, a straight boundary corner, a small triangle, loose topology and atomic rejection of malformed faces.

The smoothing oracle captures corner normals and flat and smooth areas after topology edits. The package regression compares authored and evaluated normals, indexed draw buffers, material and UV partitions, and both extrusion boundary types. The native sanitizer probe also checks invalid flag rejection and normal initialization for isolated vertices.

The paired world-space fixture checks the GLB under a rotated parent with negative and nonuniform scale. Its independent decoder reads both TRS and matrix nodes, follows the hierarchy, and compares world positions, inverse-transpose normals, UVs and the camera origin and forward vector.

```sh
LAMBDA_HOME="$PWD/lmd" ./lambda-cli.exe --no-log run test/scene3d/oracle/blender/world_export.ls
blender --background --factory-startup --python-exit-code 1 \
  --python test/scene3d/oracle/blender/world_export.py \
  -- test/scene3d/oracle/blender/reference-4.5.3.json temp/blender-world-lambda.glb
```


The UV fixture exports the same material on two meshes with reversed layer
order. The independent decoder compares float32 accessor values against
Blender's GLB and checks that each texture role selects the intended
coordinate set with a shared packed image. The normalized Boolean fixture
checks layer names, zero values on faces without a source layer, and the
active edit and render selections.

Run the four execution modes and the independent UV decoder with a built CLI.

```sh
python3 test/scene3d/oracle/blender/qualify_headless.py ./lambda-cli.exe
```

Run the export comparison on its own with these commands.

```sh
LAMBDA_HOME="$PWD/lmd" ./lambda-cli.exe --no-log run test/scene3d/oracle/blender/uv_export.ls
python3 test/scene3d/oracle/blender/uv_export.py \
  test/scene3d/oracle/blender/reference-4.5.3.json temp/blender-uv-lambda.glb
```
