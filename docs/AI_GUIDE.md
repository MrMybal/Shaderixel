# Shaderixel assistant guide

## Character textures without an editor

Run `ShaderixelCli --headless list` and inspect the inputs with
`ShaderixelCli --headless describe character.generate_skin`. Use a new absolute
output directory for every operation. Start with a small preview, for example
`{"output":"D:/Renders/Ada/Base","resolution":256,"style":"realistic"}`.
Pass the JSON on standard input to `ShaderixelCli --headless invoke character.generate_skin -`.
On Linux, use an absolute Linux path and the native `ShaderixelCli` executable.

Use `character.generate_iris` to replace the eyes on tile 1003. Pass the base
pack as `source` and the iris pack as `eyes` to `character.export_cychar_textures`.
Keep the resolution and UV layout identical. Only `character.delight_photo_uv`
needs a local ComfyUI service and a compatible checkpoint. With `ai=false` it runs
`character.flatten_light` and `character.fill_unseen` instead, without any service.

## Character skin from photos, without an editor

These functions run on the CPU with `ShaderixelCli --headless`, need no connection and
give the same files twice. They work on float linear colors, up to 16384 px per side,
rectangular textures included. Pass the same `mesh`, `mesh_up`, `unit_to_cm` and
`origin` (the point between the eyes, cm) to every call: they place the eyes, the
mouth and the cheeks. Usual order:

1. `character.project_photos` with `views`, a `meshshade.photo_views.v1` file. Mask
   hair, clothes and background per photo with `masks`. Read `gain` and `warning`.
2. `character.flatten_light` with `color` and `confidence` from step 1.
3. `character.fill_unseen` for the skin no photo shows.
4. `character.derive_maps` for the relief and the gloss read in the color.
5. `character.clean_openings` with `color`, `normal` and `gloss`: painted lashes, dark
   line of the lips, and one skin for the closed lids.
6. `character.review` with the photos and `light` (`lumiere.png` of step 2). Report
   every entry of `checks` that is not `ok`, then look at `planche.png`.
7. `character.update_unreal_textures` prepares the files and `Textures.py`. It never
   starts Unreal: run the script in the editor or with `python Textures.py --project`.

`character.blend_zones` composes a face from several people who share the same UVs:
`base`, `donors` (`zone`, `folder`, `weight`) and `tone_from`. Give it cleaned skins and
run `clean_openings` again on the result for its closed lids. A zone is a built-in name
(`eyes`, `brows`, `nose`, `mouth`, `cheeks`, `forehead`, `ears`), a PNG painted on the
UVs, or `{center, radius}`. Never write photos of people in a repository.

## Procedural materials at real scale

`surface.generate` writes the maps of a material in one call, without a project.
`paint3d.procedural` makes an editable layer in the active Paint 3D project. Both take
the same graph and give the same values. Order of work:

1. `surface.recipes`: ready materials with their size and depth. `facade_*`, `roof_slate`
   and `ground_setts` are in centimetres and millimetres. Pass `id` to read a whole graph.
2. `surface.nodes`: inputs, parameters with bounds, and what each output component holds.
3. `surface.generate` with `recipe` or `nodes`, `size` (cm), `depthMm` (mm), `width` and an
   absolute `folder`. `set` changes a few parameters: `{"bricks": {"jointMm": 12}}`.
4. Read `stats` (min, max, mean per channel) and look at the files before delivering.

Rules that avoid the usual mistakes:

- With `size` and `depthMm` the normal and the occlusion have the exact slope. Do not add
  `pbr.intensity` or `pbr.heightRange`. Keep the height on its full range.
- Give every channel its own source in `outputs`: a number, a color, or
  `{node, component, low, high, invert}`. Roughness then no longer follows the height.
- `component` is `r`, `g`, `b`, `a`, `luma` or `color`. Check `outputs` in `surface.nodes`:
  one pattern gives relief, element mask and random identity in separate components.
- Inline `code` has the signature `float4 Effect(EffectContext c)`; `c.uv` goes from 0 to 1.
- `masks` writes any node in 16-bit linear gray. In a project, use `paint3d.export_map`,
  which only measures when `file` is absent.
- The `.surface.json` written beside the maps is a recipe: pass its path in `recipe`.
- Existing files are kept unless `overwrite=true`.

Set the size of a whole project with `paint3d.relief`. `pomScale` is the depth to give to
the parallax. `paint3d.export_unreal` always delivers `Height` in 16 bits when the project
has it, and warns when POM is off.

Without an editor (Windows), run `ShaderixelCli --headless invoke surface.generate @file.json`,
or a chain with `--headless run @steps.json`:
`{"steps":[{"id":"a","op":"surface.generate","args":{}},{"id":"b","op":"...","args":{"recipe":"$a.recipeFile"}}]}`.
`--headless list all` names every operation. From Python, use `SDK/python/shaderixel.py`.

Models: `paint3d.check_source` with `expected` names the missing maps, `uvSets` lists the UV
sets and `paint3d.new` paints on the one given by `uvSet`. `paint3d.vertex_colors` writes
masks with their role in the vertices, `paint3d.export_gltf` exports them. Use
`document.save` with `compact=true` to keep recipes without their pixels.

## Paint 3D in an open editor

For Paint 3D work, call `api.status` before editing. A successful `list` only
checks the operation registry. Check `busy`, `phase` and `progress` even if
`ready` is true. Read `paint3d.info` for the available embedded maps, source
material, mask IDs, smart maps and ice profile. Import explicit PNGs or the
single GLB slot with `paint3d.import_maps`. A standalone normal requires
`normalConvention`. PNG (8 or 16 bits), JPG, TGA and BMP of any size are brought to
the project resolution (see `notes`). Pass `replace=true` to give a linked map a new
version: the layers stay and the corrections are applied again. Every operation on a
document accepts `document`, the `id` listed by `document.list`, to work on a tab that
is not shown. Use `paint3d.mask` for reversible PBR and optical adjustments,
`paint3d.generator` for geometry-driven fill masks and `paint3d.mask_preview`
for a private PNG. Do not infer thickness from missing vertex colors. For
`paint3d.ice`, identify the RGBA data source and the uniform scale explicitly.
Run `paint3d.ice_validate` with an absolute `companion` path to check CV2 data
before importing a GLB. Inspect `valid`, `code` and per-channel extrema and indices.
Use `project=true` to check geometry and UVs, then `size=4096` for conflicting
mask samples. Use `projection.nextOffset` for paging. Explicit `repairRoundoff=true`
only clamps errors up to 1e-6 in memory. Report UV overlaps independently.
Use `paint3d.preview` with `faces` and optional `islands=true` to inspect triangles.
Raster inspection channels 17 through 20 show thickness, frost, scattering weights
and a UV checker. Read `effectiveDiffusion` for the renderer-specific source.
Use `diffusionSource=ice` to override finish scattering, including on GPU rays.
On reopen, consult `resources` to distinguish stored pixels from the GLB payload.
For edited geometry with unchanged UVs, compare to `beforeMesh` with `paint3d.analyze`.
For a local reprojection, provide `selectionMask` and `baselineFolder`, check
`local` for misses, overlap and protected pixels, then review the maps before import.
Before importing a textured GLB, call `paint3d.check_source` with its absolute path.
It lists UV ranges, repeated faces, maps and factors per material, and recommends
`import_maps` or `reproject` without creating a project. For several materials or
repeated UVs, open the model with `autoUv=true` and reproject from the same file:
tiling, glTF factors and scale/offset texture transforms are applied. Deliver the
exported mesh, which has the new UVs.
Judge a tileable material on the real parts, not only on its plane. With the
material project open, `paint3d.preview_parts` draws it on up to 8 models in one
image, at the same camera and light, with their real UVs, scale and neighbouring
materials. Nothing is opened or changed. Give `slots` (names or indices) and either
keep the model's own tiling or set `period`, the size of one repeat in meters. Read
`metersPerRepeat` and `texelsPerMeter` before trusting the picture. Add a close view
with `{"frame":"material","zoom":4}`, `studio="grazing"` for relief, and `documents`
to compare open projects.
For a new UV layout, inspect the target with `paint3d.analyze`, then use
`paint3d.reproject` in a new directory. Check covered pixels, missRate and
overlaps before passing the returned maps to `paint3d.import_maps`. Use
`paint3d.projection` for linked triplanar textures or `paint3d.project_reference`
for a visible-surface paint layer. Give it `views` and `view` for the exact camera of
an aligned photo, or `views` alone (or `photos`) to blend several of them in one layer. Configure `paint3d.finish` and compare
`paint3d.preview` camera settings across views. Use `studio` for repeatable lighting. Raster previews accept
`supersample` from 1 to 4 per axis. Path tracing supports coat, thin film, frost,
single scattering, refraction and Beer-Lambert attenuation in closed geometry.
Set `unitToCm` for the source units. GPU project previews support POM and up to
32 mesh or projected decals. Set `parallax=false` for a matched baseline.
Anisotropy, depth-buffer offsets and the main-light POM shadow remain raster features.
Relief changes UV intersections and leaves triangle silhouettes unchanged.

Plan generation with `paint3d.generate` and `dryRun=true`. Inspect assignments,
estimatedSurfaceMiB, estimatedBCMiB and texelsPerCm. Pass one preset ID in
`materials` to cover the mesh, or one per slot in source order. Without a list,
slot names are matched to preset IDs, with a fallback from `style`. Supply
`seed`, `environment` and `wear` in [0,1] or `age` in years. Explicit wear wins.
Check `paint3d.bake` smart_masks status before rendering worn layers.
New generators include runoff, moisture, polish and flake. Bake unique UVs
for independent wear. When reprojecting several source materials, supply
`sourceFolder` with files like `slot-0.1001.baseColor.png`, `slot-1.1002.orm.png`
and an explicit `normalConvention` for external normals. Each source tile
needs the same map roles. Import the returned maps together.

On imported masks, `delta` adjusts roughness. `baseColorDelta` and
`emissiveDelta` take three sRGB offsets. Use `normalStrength`, `aoDelta`,
`metallicDelta`, `heightDelta`, `coatDelta`, `scatterDelta` and `transmissionDelta`
for the other channels. Keep the original .sx3d for reversible corrections.
Optical deltas are delivered separately for custom Unreal parents.
For procedural variation, set `detail=true` on `paint3d.export_unreal`
and configure `detailScale`, `variation` and `variationSeed`.
See sdk/examples/Paint3DBatch.md for automated generation, sheet and QA tools.

Use `paint3d.smart_material` with `action=list` for presets and zero-based
part, slot and vertex channel indices. Use `action=describe` for the full recipe and `action=apply` with a preset name.
Use `paint3d.semantics` to page through connected parts. Set `planes=true`
to separate planar patches. IDs start at 1. Treat name and shape scores as
heuristics. Optional `paint3d.vision` uses local Ollama. Only call `action=pull`
on explicit request. Model weights are external. For `action=classify`, use
the same partition, then poll while running. Inspect uncertain labels and
review assignments. For external masks or local SAM 3, export paired views
with `paint3d.semantic_views` and see sdk/examples/Paint3DBatch.md.

Hybrid recognition is opt-in. Check CLI capability `paint3dHybrid=1`.
Send `{"action":"classify","variant":"8b","hybrid":true,"context":"auto","limit":12}`
to `paint3d.vision` for geometry, localized close-ups and cross-checks.
Context accepts `auto`, `industrial`, `organic` or `mixed`. Review `groups` for
the model's `visualRole`, the resolved `role`, its `reason` and the visible
`members`. The model sees measured hints. Scores reflect heuristic support,
not calibrated probabilities. `copies` can include parts outside this page.
The same fingerprint and review rules apply. Omit `hybrid` to keep classic
four-view classification. Native semantics never calls Ollama.

Pass the same fingerprint, planes and reviewed assignments to `paint3d.studio`
in semantic mode with dryRun first. Other modes are hatches (height channel
and POM), vascular, ecosystem, biomech and collection. Reuse a profile from
`paint3d.reference` across assets. Roughness and metallic need calibration.
Each application adds layers. Use a fresh project or undo before varying age.
Wait for any smart_masks bake before `paint3d.review`. Findings are suggestions
and can include false positives. Use `paint3d.growth` for separate OBJ/MTL
geometry. For procedural markings, use sign instead of path in `decal.scatter`.

Use `paint3d.features` to inspect plane, crease and contact candidates. Welds are
estimates from names, concavity and near-contact. For automatic decals send
`decal.scatter` an absolute image or preset path, count, height and optionally
facing and part. Review the placements with `dryRun=true` before applying.
The operation skips unsuitable patches and returns the actual number placed.

The morphology presets are `adaptive_panels`, `layered_skin`, `dermal_scales`,
`fibrous_tissue` and `living_rock`. Use a single preset in `paint3d.generate`
or apply through `paint3d.smart_material`. Use a square UV atlas up to 4096,
a seed, and a relative frequency. Inspect the returned material IDs with
`paint3d.mask_preview`. Generators include weld, joint, assembly, panels,
technical, pores, scales, veins, tissue, fibers, moss, lichen and fungi.
Bake smart maps first for the last three, or wait for the preset's bake.
Control growth and moisture in [0,1]. For separate geometry, `paint3d.fungi`
writes an OBJ and MTL under a new absolute folder in source units. Test
density with dryRun first. Normalized size controls the tallest cap.
The layered_skin finish uses epidermisCm, dermisCm, melanin, blood and
depthCm. Set unitToCm for closed volumes. GPU previews use layered transport.
The Unreal manifest stores skinProfile and warns about single-profile SSS.
Bake smart maps before rust, corrosion or curvature. For rain and deposition
use `direction` towards the source. Preserve separate UV islands for distinct masks.
For procedural materials, read "Procedural materials at real scale" below.
Inspect the Unreal delivery report for baked and unsupported features. Use `paint3d.export_gltf` for a complete mesh package and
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
not the complete image. Use `ShaderixelCli download URI output.png` when needed, with `--overwrite` to replace a file.

When the optional documentation index is enabled, search
`cy_tools_search({view: "documentation"})`. The CyDoc link opens the complete
offline human manual. Read the English or French Markdown manual through its
registered resource URI. `readable: false` means the link needs a suitable client
reader; the index does not download it. Custom links never grant filesystem or
network access. `shaderixel://documentation/integration` contains the separate
documentation integration notes for coding assistants.
