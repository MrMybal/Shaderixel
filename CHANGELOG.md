# Changelog

## [0.3.0] - 2026-12-27
<!-- cyinstaller: severity=recommended -->
### Added
- Build materials at real scale with 15 surface nodes and seven recipes for masonry, painted wood, slate and paving.
- Export PBR maps, 16-bit height and a reusable recipe with surface.generate. Run scripts in a private Windows session with ShaderixelCli or the Python SDK.
- Choose a UV set for painting, read FBX vertex colors and export masks as glTF vertex colors.
### Fixed
- Prevent a crash when unwrapping the default sphere. Keep bottom layers in deep stacks and preserve opacity and clipping when merging down.
- Respect EXIF orientation on import and embed the document color profile in PNG, JPEG and TIFF exports.
- Keep text, shapes, paths, guides and artboards aligned when resizing or transforming an image. Protect the original photo during batch export.
- Fix seams in repeating patterns on Vulkan and keep bake margins off neighboring triangles.
### Compatibility
- Save a layered copy before rotating, stretching or mirroring an entire image. These operations can rasterize text.
- The Linux headless CLI remains limited to character operations. Use a running editor for other operations on Linux.

## [0.2.0] - 2026-12-25
<!-- cyinstaller: severity=recommended -->
### Added
- Edit text on the canvas. Click to place the caret, select words and lines, and move rotated text.
- Use eight new character tools through MCP and the headless CLI to project aligned photos, remove lighting, fill unseen areas, derive maps, clean eyelids and lips, blend facial regions, review results and prepare Unreal texture updates.
- Combine weighted photos in one Paint 3D layer and wait for an available GPU in batch jobs.
### Changed
- Process rectangular textures in strips up to 16384 pixels per side. Paint 3D projects support up to 8192 pixels per side.
- Run character.delight_photo_uv with ai=false for offline processing without a model server.
### Compatibility
- Keep copies of important projects before saving. Older builds cannot open format v4.
- Review generated texture mappings before running Textures.py in Unreal. Shaderixel does not launch Unreal automatically.

## [0.1.0-alpha.20261222] - 2026-12-22
<!-- cyinstaller: severity=recommended -->
### Added
- Try materials on up to eight models with real UVs, scale and texel density in Paint 3D or with paint3d.preview_parts.
- Generate skin, irises and wrinkle maps for character packs through the CLI and MCP. Process UV photos with local ComfyUI.
- Recover unsaved documents after a crash. Adjust the automatic save interval in View.
- Inspect source materials with paint3d.check_source, target an open document by ID and resume completed batch jobs.
### Fixed
- Reproject repeated UVs and transformed glTF textures, replace linked maps while retaining corrections, and handle sparse glTF data.
- Wait for pending effects and masks before rendering and exporting. Preserve earlier undo steps and finish pending writes on exit.
- Export opacity to Unreal and keep the project link relative to the manifest.
### Compatibility
- Back up projects before saving. Embedded maps and vertex colors can use format v4, which older builds cannot read.
- Procedural character generation works offline. UV photo processing requires a local ComfyUI checkpoint.

## [0.1.0-alpha.20261216] - 2026-12-16
<!-- cyinstaller: severity=recommended -->
### Added
- Paint 3D surface workshop with material suggestions, functional wear, procedural markings and POM hatches.
- Branching networks, surface growth, aging, reference profiles and quality checks for asset collections.
- Optional local Qwen3-VL recognition with geometry checks, close-ups, context and grouping of repeated parts.
- MCP and SDK controls for surface workflows, batch review and ice diagnostics.
### Changed
- Improved material transfer, relief, skin rendering and Unreal export.
### Compatibility
- Hybrid recognition is off by default. Ollama and model weights are optional and installed separately.
- Review suggested roles before applying materials. Rebuild ShaderixelLink from the included sources for updated Unreal parameters.

## [0.1.0-alpha.20261215] - 2026-12-15
<!-- cyinstaller: severity=recommended -->
### Added
- Smart material stacks, physical edge wear, shelter-aware deposits, vertex colors, part and slot masks.
- Seven procedural effects and editable six-channel PBR graphs through Paint 3D, MCP and the SDKs.
- Studio lighting, raster supersampling, glass, amber, volume attenuation and single scattering.
- Embedded GLB maps, UV diagnostics, reprojection, ice profiles, batch review and glTF and Unity delivery.
### Fixed
- Painted project layers take precedence over imported material slots in path tracing.
- Material and decal POM use adaptive shadow sampling and can write relief depth.
### Compatibility
- Rebuild ShaderixelLink from the bundled sources for new Unreal material parents.
- POM, decals and anisotropy remain raster only. Use closed meshes for volume attenuation.

## [0.1.0-alpha.20261214] - 2026-12-14
<!-- cyinstaller: severity=recommended -->
### Added
- Offscreen Paint 3D previews with temporary camera, exposure and parallax controls.
- Material-only Unreal export, automatic export revisions and UV diagnostics.
- Editor readiness probe and separate operation, alias and interface counts.
### Fixed
- Unreal exports now accept empty folders while protecting existing files.
- Repeating UVs retain parallax in Paint 3D and Unreal. POM mesh imports use full-precision UVs.
- Windows Unreal Link prefers the verified installation and ignores temporary test sessions.
### Compatibility
- Rebuild ShaderixelLink from the included sources and re-export tiled materials for the new POM parent.

## [0.1.0-alpha.20261213] - 2026-12-13
<!-- cyinstaller: severity=recommended -->
### Added
- Projected and mesh decals in Paint 3D, with editable placement, MeshShade exchange and glTF/OBJ export.
- Parallax occlusion mapping for materials and decals, with filtered height sampling and adaptive intersection refinement.
- Opaque PBR export, shared parent materials, editable instances and a standalone HLSL node in the Unreal integration.
- API explorer and shared discovery, validation and execution for the editor, MCP, CLI and plugin SDKs.
### Compatibility
- Keep a backup of projects before saving decals in the new format. Standard glTF viewers use PBR textures without dynamic parallax.

## [0.1.0-alpha.20261205] - 2026-12-05
<!-- cyinstaller: severity=recommended -->

- Embedded Code Mode and the on-demand documentation index are enabled by default; builds without Code Mode retain the standard gateway.

- CyMCPSDK 0.8.0: on-demand MCP/chat discovery, domain categories with compatible legacy names, native result grep with retained pages, optional embedded Code Mode and lazy offline documentation resources.
- Optional shared CyInsightLib tracing with static scope names and application-owned session lifetime; portable integration tests for Windows, Linux and Android.

## [0.1.0-alpha.20261128] - 2026-11-28
<!-- cyinstaller: severity=recommended -->
### Added
- Native Linux x64 packages: offline .run setup, Debian/Ubuntu .deb and a complete managed portable ZIP.
- Autonomous Windows/Linux portable updates with per-copy data, relocation support and rollback.
### Changed
- Packaging reissue (2026-11-29): use the real Shaderixel name for installation folders, shortcuts and uninstall labels; retain custom destinations and the validated application binaries.
- All supported update paths use the published CyInstaller 0.1.0 engine from each installation or portable copy.
- Explicit GitHub verification mode: HTTPS and SHA-256; no Ed25519 signature or signing key is used by this distribution.
- Complete English/French CyDoc 0.2.0 documentation, practical learning paths and accessible graph/diagram reading.
- CyModelHub shared model catalogue integration and current CyMCPSDK discovery/access profiles.
### Migration
- Older Inno Setup and unmanaged portable copies require the new offline setup or a fresh managed portable extraction.
- An existing Ed25519/root-trusted CyInstaller installation cannot downgrade its trust through an ordinary GitHub-mode update; use a separate fresh installation and explicit data migration.
- Application identity and installed configuration/data locations are preserved. New managed portable data stays in UserData/ inside its own folder.

## [0.1.0-alpha.20261126] - 2026-11-26
<!-- cyinstaller: severity=recommended -->
### Changed
- CyInstaller now handles signed updates, installation, repair and rollback.
- Existing update preferences and user data are preserved during migration.
- CyMCPSDK 0.7.5 includes bounded local MCP discovery and public identity advertisements.
- The Free MCP profile remains tokenless; saved profiles keep their existing permissions.

## [0.1.0-alpha.20261120] - 2026-11-20
- Free MCP profile and native assistant, CLI, D3D12 and Vulkan applications.
