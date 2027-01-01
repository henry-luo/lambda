# Lambda Scene Package

**Status:** current design and completed package rename, 2026-12-02

This document describes the `lambda.scene` package and its general-purpose
API name. The detailed rendering vocabulary and profiles remain in
[Radiant's scene design](radiant/Radiant_Design_WebGL.md) and the
[native scene systems design](radiant/Radiant_Design_Scene3D.md). The
[package reference](../doc/Lambda_Packages.md#27-scene--native-scenes)
describes the current public surface.

The [NURBS modeling design](radiant/Radiant_Design_Scene3D_NURBS.md) and
[Scene3D implementation plan](impl/Radiant_Impl_Scene3D_NURBS.md) describe
analytic authoring and derived runtime meshes. See the [NURBS package
reference](../doc/Lambda_Packages.md#nurbs-modeling) for the implemented
profile and the [Canopy studio demo](../test/demo/scene3d/nurbs.ls).
S9.1.2 and S12.1.1v5 apply to source edits. Only prepared buffers cross
the D9.5.6v2 host boundary.

Under [D10.1.11v2](../doc/Lambda_Formal_Design.md#d101-document-formats),
the [Scene3D mapping design](Lambda_Design_Scene_USD_Mapping.md) keeps USD
declarations and edit mappings outside the scene. The [USD integration
proposal](Lambda_Design_Scene_USD.md) covers layers, composition and packaging.
[Static interchange and inline polygons](../doc/Lambda_Packages.md#static-usd-interchange) use the same preparation path as direct scenes.

## Format-independent authoring

**D10.1.11v2 · 2027-01-01.** Scene3D is a format-independent authoring language.
An authored object has the same fields whether a script created it or an adapter
read it from USD, glTF or another format. Keep source declarations, paths and
edit mappings in the adapter's document. Preserve a polygon or analytic patch
through editing. Prepare triangles for a runtime consumer without changing
the authored object. An exporter must report any unsupported conversion.

## Purpose

The package describes visual scenes as Lambda values. A scene can contain
geometry, materials, lights, cameras, animation and other resources arranged
in a hierarchy. Radiant presents the description in a document and provides
live controls through its host interface.

The name `scene` is shorter and consistent with packages such as `image`,
`paint` and `physics`. It also describes the shared scene abstraction without
restricting its intended use to a particular dimensional presentation. A
scene can present 3D geometry, flat 2D content, or 2.5D compositions such as
sprites and planes arranged with depth. The current orthographic camera,
planes and sprites already provide building blocks for these presentations.
The rename itself does not add a separate 2D engine or promise new 2D APIs.

## Current design

`lambda.scene` is a shipped source package under **D9.3.4**. Its `scene`
constructor creates an ordinary `<scene>` element, and children describe
the scene graph. Groups provide hierarchy and transforms. Resources can be
embedded or referenced by ID. `normalize` validates and supplies defaults;
`validate` checks admission and returns true or an error. Constructors and
validation operate as pure functions under **S12.1.1v5**. Asset loading has
the source-value contract described in the package reference.

```lambda
import s: lambda.scene

let world = s.scene([
    s.camera({id: "camera", position: [0.0, 2.0, 4.0]}),
    s.light('ambient'),
    s.mesh(s.box(), s.material('basic', {color: "#b97836"}))
], {camera: "camera", width: 640, height: 400})
s.normalize(world)^
```

The public constructors cover perspective and orthographic cameras, lights,
primitive and buffer geometry, meshes, points, sprites, lines, materials,
textures, environments, LOD, animation tracks, particles and effects.
Transforms use a right-handed coordinate system with +Y up. Rotations are in
radians and camera field of view is in degrees. CSS controls the viewport size;
`viewBox` and `preserveAspectRatio` fit its logical projected frame. See the
package reference for options and supported profiles.

The source package contains focused modules for modeling and validation,
transforms, animation, assets, shapes, cameras, environments, effects,
postprocessing, particles and picking. `scene.motion` supplies character
and motion tools. `scene.outdoor` supplies outdoor presentation helpers.
`scene.document` supports asset document presentation, and `scene.viewer`
provides retained camera controls. Physics and navigation have their own
packages and scene integration modules.

### Execution and ownership

Radiant owns rendering, GPU resources and the published image under **D5.5.1
/ D5.5.2**. `lambda.scene.runtime` exposes procedural playback, stepping,
snapshots, animation, particle and audio operations through `radiant.scene`.
The Lambda–Radiant boundary follows **D9.5.6v2**, and the runtime core does
not require Radiant. Authored descriptions and transient playback state follow
**S12.1.5v2**. Pure scene construction is available without graphics, while
rendering requires a supported graphics host. The package reference identifies
the qualified native macOS OpenGL profile and individual feature limits.

## Naming decision

The package path is `lambda.scene`, following the source-tree mapping in
**D9.3.4**. Its submodules use the same prefix. Constructors and scene values
retain their existing semantics under **S12.1.1v5**.

The proposed public spelling is:

```lambda
import scene: lambda.scene
import motion: lambda.scene.motion
```

The root element is `<scene>`. Live scene operations use `radiant.scene`
through the existing Lambda–Radiant boundary under **D9.5.6v2**. The old
package path, root element and host operation have been removed without aliases.

## Migration and qualification

The [implementation record](impl/Lambda_Impl_Scene_Rename.md) records the
package move, element and host-operation rename, first-party callers, demos,
documentation and verification state.

Future 2D or 2.5D APIs, if needed, require their own design and qualification.
The name change alone leaves the current renderer's coordinate conventions,
capabilities and platform limits in effect.
