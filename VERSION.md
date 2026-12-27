# Shaderixel — version notes

[English](VERSION.md) · [Français](VERSION.fr.md) · [README](README.md)

## 0.3.0 · Materials at real scale and more reliable editing

- Build a tiled wall, roof or pavement with 15 new nodes and seven material recipes. Set the repeat size in centimetres and the relief depth in millimetres. Color, height and roughness can each use a different source.
- Run `surface.generate` to write the maps, a 16-bit height image and a reusable `.surface.json` recipe. On Windows, use `ShaderixelCli --headless list all` or the [Python module](sdk/python/shaderixel.py) with a compatible GPU. Linux headless mode still covers character operations only.
- Choose the UV set to paint on import. Use glTF to transfer masks as vertex colors. The Unreal package includes height even when parallax is off.
- Automatic UVs on the default sphere, deep layer stacks and Merge Down with clipping or partial opacity have been fixed. Photos open in their EXIF orientation. PNG, JPEG and TIFF exports preserve the document color profile.
- **Keep an editable copy before transforming the entire image.** Rotating, stretching or mirroring text this way can turn it into pixels. Bake margins now stop at neighboring triangles, so rebaked edges can change slightly.

[Downloads and SHA-256 checksums](https://github.com/MrMybal/Shaderixel/releases/tag/v0.3.0)

## 0.2.0 · Text on the canvas and character skin from photos

- Choose **Text** (T) and click on the image to type or edit a text layer. Double-click to select a word and triple-click to select a line.
- Use `ShaderixelCli --headless list` to discover the 12 character operations. Eight new tools are available through both MCP and the CLI. Start with `character.project_photos`, then correct lighting, fill occluded areas, derive maps and clean eyelids and lips. Use `character.blend_zones` to combine regions and `character.review` to check the result against the photos.
- For offline UV photo processing, pass `ai=false` to `character.delight_photo_uv`. The AI path still requires a local ComfyUI checkpoint.
- Combine weighted views in one Paint 3D layer. Projects support up to 8192 pixels per side. The offline skin tools handle rectangular textures up to 16384 pixels per side.
- `character.update_unreal_textures` prepares a script to update existing Unreal textures. Check the asset names before running it. Keep a backup of your work.

[Downloads and SHA-256 checksums](https://github.com/MrMybal/Shaderixel/releases/tag/v0.2.0)

## 0.1.0-alpha.20261222 · Material previews, character textures and recovery

- Use **Try on parts** in Paint 3D to compare a material on up to eight models with their own UVs and scale. Check the size of one repeat and the texel density before exporting.
- Inspect textured models with `paint3d.check_source`. Reprojection now handles repeated UVs, glTF material factors and texture scale and offset. Replace linked maps with `replace=true` to keep layers and reapply corrections.
- Generate skin and iris textures across four canonical UDIM tiles. Run `ShaderixelCli --headless list` for the character tools and export wrinkle maps for Unreal. UV photo processing requires a local ComfyUI instance and a compatible checkpoint.
- After an unexpected shutdown, select **Recover**, review each document and save it under a new name. **View → Automatic save** defaults to five minutes.
- **Keep a copy of important projects before saving.** Projects with embedded maps or vertex colors can use format v4, which older builds cannot open. Batch jobs can use `--resume` to reuse completed, unchanged results.

[Downloads and SHA-256 checksums](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261222)

## 0.1.0-alpha.20261216 · Surface workshop and part recognition

- Paint 3D identifies components and proposes materials, functional wear, markings and recessed hatches. Organic tools add branching networks, fibers, colonies and mesh growth.
- Share palettes and detail scale across a collection with reference profiles. Quality checks flag seams, repetition and decal placement issues.
- Hybrid recognition is optional and off by default. With local Ollama and Qwen3-VL, Shaderixel renders close-ups, groups repeated parts and checks suggestions against geometry, names and materials. Review roles before applying them. Model weights are downloaded separately.
- MCP and SDK users can access the workshop, ice diagnostics and batch tools. Existing projects and native recognition remain usable without Ollama.
- Relief and skin masks, reprojection and material transfer have been updated. Rebuild ShaderixelLink from the bundled sources for new Unreal parameters.

## 0.1.0-alpha.20261215 · Procedural materials and studio rendering

- Paint 3D adds two smart materials, Acier de radoub and Cuivre de toiture. Set wear width in centimeters, select parts, material slots or vertex colors, and account for shelter when placing deposits.
- Seven new procedural nodes cover industrial patterns, noise, distance fields, island fills and distortion. A height field can drive six editable PBR maps.
- Material and decal POM now support adaptive self-shadowing and depth buffer writes. Raster previews support up to 4 × 4 samples per pixel.
- Path tracing uses painted project layers and supports surface finishes, refraction, absorption in closed volumes and approximate single scattering. POM, decals and anisotropy remain raster only.
- Agents can import embedded GLB maps, inspect UVs, reproject textures, edit graphs and masks, and compare renders under four lighting presets. The SDK includes a Windows batch runner and Unreal verification examples.
- glTF export and Unity texture sets complement Unreal delivery. Rebuild ShaderixelLink from the bundled sources and re-export affected materials to use the new parent materials.

## 0.1.0-alpha.20261214 · Unreal export and POM previews

- Unreal export accepts empty folders and can create a new revision without overwriting an earlier export. Material-only packages avoid duplicate geometry.
- Paint 3D can preserve repeated UV coordinates on import. ShaderixelLink selects a tiled POM parent and uses full-precision UVs for meshes imported with POM.
- `paint3d.preview` renders with and without parallax at fixed camera and exposure settings. It preserves normal maps and the interactive view.
- `api.status` checks editor responsiveness before a batch. The catalog separates operations, aliases and interface entries.
- On Windows, ShaderixelLink prefers the verified CyInstaller installation. Isolated tests leave its path intact.
- To use the tiled POM parent, update the ShaderixelLink sources in your Unreal project, rebuild the plugin and re-export materials that use repeating UVs.

[Release and SHA-256 checksums](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261214)

## 0.1.0-alpha.20261213 · Decals, parallax and shared API

- Paint 3D now supports editable projected and mesh decals, project persistence, MeshShade exchange and glTF and OBJ export.
- Materials and decals support parallax occlusion mapping with filtered height sampling and adaptive refinement. Unreal uses a standalone HLSL node.
- Unreal export adds opaque PBR materials, shared parents and configurable instances. ShaderixelLink sources are included.
- The API explorer lets you discover, validate and run operations shared with MCP, the CLI and SDKs.
- Keep a copy of existing projects before saving decals. Standard glTF viewers display PBR textures without dynamic parallax.

[Release and SHA-256 checksums](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261213)

## 0.1.0-alpha.20261205 · Embedded assistant orchestration

- CyMCPSDK 0.8.0 with embedded Code Mode and on-demand documentation enabled by default.
- Search API categories, load individual schemas, filter and page retained results without replaying commands.
- Compatible `shaderixel.*` operation names, existing access profiles and explicit user preferences are preserved.
- Windows and native Linux packages rebuilt locally, with the offline manual and the existing CyInstaller update/rollback mechanism.

[Release](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261205)


## 0.1.0-alpha.20261128 · Windows and native Linux alpha

- Published CyInstaller 0.1.0 engine; explicit GitHub mode with HTTPS and SHA-256, without an Ed25519 signature or signing key.
- Windows x64 offline setup and managed portable ZIP; Linux x64 `.run`, `.deb` and managed portable ZIP, with complete runtimes, examples and offline documentation.
- Each portable copy owns its updater and relative UserData folders, including after moving it. Debian installations retain normal per-user XDG storage.
- CyDoc 0.2.0 bilingual manual, practical reading paths, accessible diagrams and searchable graph text views.
- CyModelHub shared catalogue and current MCP/CLI integration.
- Older unmanaged copies require a fresh setup/extraction and explicit preference migration. Existing Ed25519/root trust cannot be downgraded by an ordinary update.

[Release and SHA-256 files](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261128)


## 0.1.0-alpha.20261126 · Local integration

- CyInstaller 0.1.0: signed updates, startup confirmation and rollback.
- One process adapter, offline setup and migration preserving preferences and data.
- CyMCPSDK 0.7.5 at `35d2d4f`, MCP discovery and existing access profiles.

## 0.1.0-alpha.20261120 · Alpha

Windows x64 installer and portable ZIP with D3D12, Vulkan and `ShaderixelCli.exe`.

- Updated to CyMCPSDK 0.7.2 at commit `e562c73`.
- Free is the default for settings without a saved profile. When MCP is enabled, local clients can use the address alone to call every exposed operation. Arguments are still validated.
- Local controlled applies Shaderixel's permissions. Token only requires a Bearer token. Protected combines both controls. The app preserves saved profile choices.
- The README, assistant guide and offline manual explain the four profiles and how to connect the CLI and external MCP clients.

[Source history](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261120)

## 0.1.0-alpha.20261119.1 · Alpha

Windows x64 installer and portable ZIP with D3D12, Vulkan and `ShaderixelCli.exe`.

- The in-app assistant, CLI and local MCP server share the CyMCPSDK 0.7.0 operation registry.
- Paint 3D operations cover projects, material channels, camera, brush strokes, particle scripts and replay, baking and PBR texture export.
- The assistant can inspect visible controls, capture the main Shaderixel window, navigate menus and send input within that window. Editing and file access use separate permissions.
- Particle emission now uses the correct ray range in orthographic views.
- The offline manual and the assistant guide describe setup, permissions and CLI examples.

[Source history](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261119.1)

## 0.1.0-alpha.20261119 · Alpha

Windows x64 installer and portable ZIP with D3D12 and Vulkan executables.

- Paint 3D adds surface painting and retouching tools, with updates to UDIM handling and texture export.
- The new particle brushes include rust, mud, rain and dust. The Simulation tab can edit scripts for emission, evolution and impact and replay the last stroke.
- Scripts can define controls, conditional groups and defaults. Wandering Drops demonstrates the impact modes, bounce strength and group resets.
- The Windows minimize, maximize and close controls are integrated into the Shaderixel menu bar.

## 0.1.0-alpha.20261106 · Alpha

Published on **2026-11-06** for **Windows x64**. This experimental release is
intended for testing and feedback.

[Source history](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261106)

### Changes in this alpha

The 2026-11-06 release updates the in-app and online CyDoc documentation:

- Complete English/French editions with common page and section identifiers.
- Task-based navigation, top search, themes and retained reading positions.
- Local illustrations, workspace galleries and interactive saved function graphs.
- Public C/Python API signatures, parameters and examples.
- Contextual F1 and help for selected tools, brushes, commands and nodes.
- Practice projects, compatible legacy links and the complete offline reader.

Earlier alpha improvements remain included: typed numeric controls, fractional
pixel/percentage dimensions, editable layer baking, UI UV/UI Toolkit libraries
and verified GitHub installer updates. They predate this documentation release.
The repository README and website may evolve independently of the published
installer; layout changes do not create a new binary version.

### Known issues and documented limitations

The release notes do not provide a bug-by-bug list. Consult the
[issue tracker](https://github.com/MrMybal/Shaderixel/issues) for reported defects.
The following documented constraints are not an exhaustive bug list:

- **Platforms:** Windows x64, Windows 10 version 2004 or later. D3D12 and Vulkan
  each need a compatible GPU and driver. No Linux or macOS package is published.
- **Alpha projects:** features and native file formats may change. Keep editable
  originals and separate delivery exports.
- **Photo development:** camera-file support depends on the available decoder.
  Lens XML profiles are external and not bundled. Photo-to-PBR maps estimate
  surface properties from an image.
- **AI:** ComfyUI needs a running server, installed models and compatible API
  workflows. Specialized depth/PBR presets need a supplied workflow; presets
  do not install models or custom nodes.
- **UV/SDF data:** use 32-bit float documents and the proper data interpretation.
  UI texture states use explicit values; widget events belong to the host UI.
- **Animation:** frames share layer content. Separate painted poses need separate
  layers or independent smart objects. Video export samples at 30 fps; GIF has
  additional timing and color constraints.
- **Unreal Engine:** connector sources must be built for the target Unreal
  Editor. Engine-specific prebuilt plugins are not included.
- **Offline help:** keep `Documentation.html` and the complete `DocData/` together
  inside the application's `Documentation/` directory.

See [troubleshooting](https://mrmybal.github.io/Shaderixel/Documentation.html#/en/troubleshooting),
[AI setup](https://mrmybal.github.io/Shaderixel/Documentation.html#/en/ai),
[animation](https://mrmybal.github.io/Shaderixel/Documentation.html#/en/animation)
and [Unreal integration](https://mrmybal.github.io/Shaderixel/Documentation.html#/en/unreal-link).

### Updating and reporting problems

Use **Help > Check for updates...** with alpha releases enabled. Startup checks
follow the saved preference; downloading and installing remain explicit actions.
The first 2026-11-03 installer needs a one-time manual upgrade to enable updates.

Report problems through the [Shaderixel issue tracker](https://github.com/MrMybal/Shaderixel/issues)
with the version, D3D12/Vulkan backend, GPU/driver, reproduction steps and a minimal
project when possible. Review shared files and logs before attaching them.
