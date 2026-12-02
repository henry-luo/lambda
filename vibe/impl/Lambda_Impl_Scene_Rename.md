# Lambda Scene Package Rename Implementation Plan

**Status:** implementation complete; native qualification blocked, 2026-12-02  
**Design:** [Lambda Scene Package](../Lambda_Pkg_Scene.md)

## Current checkpoint

- Goal: migrate `lambda.scene3d` to `lambda.scene`, `<scene3d>` to `<scene>`,
  and `radiant.scene3d` to `radiant.scene`, including callers and demos.
- Worktree: `/Users/henryluo/Projects/Lambda-opus`. The tree contains unrelated
  changes, including documentation and Radiant files. Preserve them.
- Decision: remove the old package and submodule paths, element name and host
  operation. Do not add aliases or a deprecation period. Existing scene
  behavior should carry over to the new names.
- Scope: package paths, scene element and host operation, and their consumers.
  CLI demo names and internal renderer identifiers are separate surfaces.
- State: package directory and root module are moved. First-party imports,
  scene element spellings and the `radiant.scene` registration have been
  migrated across source, tests, demos and current docs. `make build` passed.
  Scene/physics script checks pass 56/56 after fixing the retained
  `scene3d-asset` parser type, physics root admission and renamed diagnostic
  expectations. The Lambda baseline ran 5,183/5,227 tests and failed 44 before
  these corrections. It included scene format and physics failures, plus
  independent serve, JS, MIR GC, runtime and integration failures.
  `make test-scene3d` and a direct native ragdoll view test both stall before
  event results, including with `LAMBDA_HEADLESS_GLFW_WINDOW=1`. The log stops
  during pool cleanup and reports macOS service errors. The Radiant baseline
  also timed out four scene workers and the document suite at 120 seconds.
  Test262 was stopped before compilation because its target began a release
  build in this worktree. `git diff --check` passes, and source searches find
  no old public package, element or host-operation names. The remaining old
  names are internal native helpers or this migration record.
- Next: rerun native scene and Radiant baselines in an environment where
  headless view child processes complete. Test262 needs the supported release
  build workflow outside this worktree. The 56 focused scene/physics script
  cases pass, but aggregate and native rendering qualification remain open.

## Contracts and inventory

**D9.3.4** maps shipped package paths to the source tree. The migration moves
`lmd/package/scene3d.ls` to `lmd/package/scene.ls` and
`lmd/package/scene3d/` to `lmd/package/scene/`, preserving submodule structure.
The scene value and purity contract follows **S12.1.1v5**, authored and live
state follow **S12.1.5v2**, and the Radiant boundary follows **D9.5.6v2**.
The names change while these contracts continue to apply.

The initial search found imports in package code, tests, demos, docs and design
records. In particular, `lambda/main.cpp` names
`lambda.scene.document` for GLB document viewing. Search tracked and relevant
untracked source, scripts, configuration, generated inputs and fixture content
for package paths, `<scene>`, tag-name comparisons and `radiant.scene`.
Inspect dynamic module names and command-line launch paths as well as imports.
Classify historical
records separately from current instructions and executable examples. Check
submodule ownership before modifying linked or external corpora.

## Implementation

1. Record the inventory and baseline worktree state. Inspect module resolution
   and package installation or packaging rules for hard-coded paths. Identify
   external consumers that can be migrated within the authorized checkout and
   report any remaining external dependencies.
2. Move the root package and its directory. Update all internal imports,
   including nested modules, to `lambda.scene`. Rename the constructed root
   element and the Radiant host operation, including registration, dispatch,
   validation and rendering recognition. Preserve exported functions, scene
   behavior and error handling. Follow **D9.3.4** without old-name aliases.
3. Migrate package consumers, demo scripts, launchers and integration points,
   including the GLB viewer's module string in `lambda/main.cpp`. Update test
   scripts, helpers, fixtures and expected outputs when their contents actually
   encode a renamed public name or its diagnostic. Keep behavior expectations
   intact. Update authored scene elements, markup, selectors and live host
   calls. Inspect every match rather than blindly replacing `scene3d`, since
   references can also name renderer internals or file formats.
4. Update current package documentation, examples, navigation and active
   implementation records to name `lambda.scene`. Retain historical evidence
   as history where it describes the old path. Update generated files through
   their source and generator when applicable. Preserve unrelated worktree edits.
5. Search again for old package paths, element names and host calls. Account
   for each remaining match as historical or a specific external dependency.
   Confirm old imports and host calls fail through normal resolution and the
   old element is no longer recognized as a scene viewport.

## Verification and completion

- Read Developer Guide §7 before building or testing. Record the tested commit,
  dirty changes, executable and build profile with results.
- Exercise the root import and representative nested imports, `<scene>`
  recognition, normalization, validation and `radiant.scene` access through
  normal entry points. Cover GLB
  document dispatch and representative demos, including an existing flat or
  layered scene and a 3D scene. Check visible rendering where the host permits.
- Run the focused scene tests, including `make test-scene3d`, and relevant demo
  or replay tests. Run `make test-lambda-baseline`, `make test262-baseline`,
  and the Radiant baseline at the session milestone. Report each gate and any
  environment limitations separately, in accordance with **D9.4.5**.
- Complete only when first-party consumers use the new package, element and
  host names, the old names are removed, and normal scene and GLB entry points work.
  Record failures, external consumers and any unverified graphics behavior in
  this plan rather than treating a focused pass as aggregate qualification.
