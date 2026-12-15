# Shaderixel assistant guide

For Paint 3D work, call `api.status` before editing. A successful `list` only
checks the operation registry. Check `busy`, `phase` and `progress` even if
`ready` is true. Read `paint3d.info` for the available embedded maps, source
material, mask IDs, smart maps and ice profile. Import explicit PNGs or the
single GLB slot with `paint3d.import_maps`. A standalone normal requires
`normalConvention`. Use `paint3d.mask` for reversible roughness corrections,
`paint3d.generator` for geometry-driven fill masks and `paint3d.mask_preview`
for a private PNG. Do not infer thickness from missing vertex colors. For
`paint3d.ice`, identify the RGBA data source and the uniform scale explicitly.
For a new UV layout, inspect the target with `paint3d.analyze`, then use
`paint3d.reproject` in a new directory. Check covered pixels, missRate and
overlaps before passing the returned maps to `paint3d.import_maps`. Use
`paint3d.projection` for linked triplanar textures or `paint3d.project_reference`
for a visible-surface paint layer. Configure `paint3d.finish` and compare
`paint3d.preview` camera settings across views. Use `studio` for repeatable lighting. Raster previews accept
`supersample` from 1 to 4 per axis. Path tracing supports coat, thin film, frost,
single scattering, refraction and Beer-Lambert attenuation in closed geometry.
Set `unitToCm` for the source units. POM, decals and anisotropy are raster only.

Use `paint3d.smart_material` with `action=list` for presets and zero-based
part, slot and vertex channel indices. Use `action=apply` with a preset name.
Bake smart maps before rust, corrosion or curvature. For rain and deposition
use `direction` towards the source. Preserve separate UV islands for distinct masks.
Call `paint3d.procedural` with no arguments to create a sample six-channel
material. Read the graph back with its `material` ID. Send ordered `nodes`
with unique IDs, library effects or reviewed inline Slang and upstream `inputs`.
The optional `height` names the output node. Change `pbr` separately to keep the graph.
The library includes sx_industrial, sx_ridged, sx_distance, sx_flood,
sx_slope_blur, sx_warp and sx_height_pbr. Inspect the Unreal delivery report for baked and unsupported
features. Use `paint3d.export_gltf` for a complete mesh package and
`paint3d.export` for Unity texture sets. Reproducible recipes, contact sheets
and Unreal verification are documented in `SDK/examples/Paint3DBatch.md`.

Inspect the active document with `document.info` before editing. Search the API
with `cy_tools_search`, load only the needed schemas with `cy_tools_describe`,
then use `cy_tools_call`. `view: "categories"` returns domain names and function
counts. Use `category: "layer"` or `category: "paint3d"` to restrict the search.
All original `shaderixel.*` names remain available as compatibility names, with
the same arguments, results and permissions. Plugin prefixes remain unchanged.

List effects before adding a filter. Controlled profiles apply the Assistant
panel's write and file permissions to every call, including calls inside scripts.
Validate errors before continuing. Save explicitly: editing never saves a file
automatically. `document.save` needs an absolute path and `overwrite: true` to
replace a file. An interrupted or failed chain does not roll back completed edits.
Never replay a mutation to recover a missing result.

`cy_tools_call` accepts `grep: {text, ignore_case, limit, context_lines}`. The SDK
executes the command once, retains its complete result and returns filtered lines.
Continue with `cy_resources_grep` using `resource.uri`, `nextCursor` and exactly
the same search options. A retained resource belongs to its caller, expires and
has bounded storage. This grep does not run an external program.

When enabled, `cy_tools_execute` accepts an async JavaScript function body:

```js
const doc = await tools.call('document.info', {});
const effects = await tools.call('effect.list', {limit: 3});
return {width: doc.width, height: doc.height, effects: effects.effects};
```

Only the returned value and completed call count reach the agent. The application
embeds the interpreter; there is no Node.js, shell, file, network or environment
API in the VM. Tools retain their application permissions and cancellation.
Without Code Mode, call each API through `cy_tools_call`.

`render.image` and `ui.capture` return private PNG resources. Follow the manifest's
`firstUri` and each chunk's `nextUri` through `cy_resources_read`. A preview is
not the complete image. Use `ShaderixelCli download URI output.png` when needed.

When the optional documentation index is enabled, search
`cy_tools_search({view: "documentation"})`. The CyDoc link opens the complete
offline human manual. Read the English or French Markdown manual through its
registered resource URI. `readable: false` means the link needs a suitable client
reader; the index does not download it. Custom links never grant filesystem or
network access. `shaderixel://documentation/integration` contains the separate
documentation integration notes for coding assistants.
