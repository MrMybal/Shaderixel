---
id: getting-started
title: Getting started
description: Discover the editors, make a first image and choose a practical learning path.
section: Start here
order: 0
previous:
next: workspace
revision: 8a4bb6c95387d8ea
---

Shaderixel is a GPU image editor for painting, compositing and texture work. Start with editable layers, connect complete image operations in the main graph, or build the per-pixel calculation of an effect in the separate effect editor. Paint 3D extends the workflow to materials on a mesh.

```image
{"id":"layers-view","src":"assets/manual/layers_view_en.png","alt":"Layer workflow: canvas, generated graph and editable properties.","controls":"minimal"}
```

Begin with the five-minute exercise below, then follow **Next** through the workspace, documents, layers, painting, guided projects and delivery. The navigation tree remains available for direct reference.

**Using this manual.** Help > Documentation and F1 open the complete local manual. F1 uses the focused editor, active tool or selected effect; Properties > Selection help and the graph node context menu offer the same reference. Help > Documentation reopens the last page requested by the application. Unknown functions open the libraries chapter; custom effect overrides open effect authoring.

Search at the top finds pages and matching sections; Ctrl+K opens the search dialog. Filter by content type or code language, then clear filters to widen the search. English and French share the same page and section addresses. Reading mode hides navigation; My space holds bookmarks and notes when local storage is available. Browser zoom adjusts reading size. Images and diagrams enlarge inside the reader; Escape closes the enlargement.

## Install and launch {#install-and-launch}

Use the Windows x64 installer or extract the complete portable ZIP into a writable folder. Shaderixel.exe requires Windows 10 version 2004 or later and a D3D12-capable GPU; ShaderixelVk.exe uses a compatible Vulkan driver. The per-user installer includes runtime libraries and needs no administrator rights. It proposes %LOCALAPPDATA%/Programs/Shaderixel on Windows or $HOME/.local/opt/Shaderixel for a Linux .run; you can choose another writable folder. Existing managed installations keep their recorded path. To change that path, back up personal files outside the program, uninstall while retaining configuration/data, then reinstall in an empty destination. Do not rename an installed folder or edit its receipt. The native .deb keeps /opt/mrmybal.shaderixel. Native Linux x64 packages include an offline .run, a Debian/Ubuntu .deb and a managed portable ZIP, targeting Ubuntu 24.04 or a compatible system with a Vulkan driver.

Help > Check for updates uses the installed CyInstaller engine for checking, verification, installation and rollback. Managed portable copies keep their updater and UserData folders locally and update directly. To move from an older Inno Setup or unmanaged portable installation, back up personal data first. If the intended destination is occupied, use the verified old uninstaller and check the destination is available before the new setup. A first portable extraction uses a separate empty directory and an explicit preference import. GitHub mode verifies HTTPS downloads and SHA-256; this distribution does not use Ed25519 signatures. Keep editable projects and linked assets separately from the installed application.

## First image in five minutes {#first-image-in-five-minutes}

Prerequisites: Shaderixel is running, a writable project folder is available, and Layers mode is selected. No AI service, downloaded resource or graph knowledge is needed.

```steps
{"items": [{"title": "Create a canvas", "body": "Choose File > New, set width, height and precision, then choose Layers mode. Alternatively open an image with Ctrl+O.", "result": "A document tab and its canvas appear.", "troubleshooting": "If the canvas is hidden, restore its panel from Window; see [workspace](doc:workspace)."}, {"title": "Paint a visible stroke", "body": "Select a pixel layer in Layers, choose Brush (B), pick a foreground color and paint.", "result": "The stroke appears on that layer.", "troubleshooting": "Check layer lock, visibility, opacity and the image thumbnail. Clear an unintended selection; see [painting](doc:painting)."}, {"title": "Keep an effect editable", "body": "Add an effect as a layer filter. Change a parameter in Properties, then disable and enable the filter to compare.", "result": "The appearance changes while the original painted layer remains available.", "troubleshooting": "Select the intended layer and filter; see [layers](doc:layers)."}, {"title": "Hide part of the layer", "body": "Add a layer mask and paint black on its mask thumbnail. Select the image thumbnail again to paint color.", "result": "The masked area becomes hidden without erasing the layer content.", "troubleshooting": "If the whole layer disappears, inspect the mask fill and opacity; see [masks](doc:masks)."}, {"title": "Save the project and export an image", "body": "Press Ctrl+S to save a native .sxl document. Use File > Export or Export As to write a PNG in your chosen folder.", "result": "You have an editable project and a separate image that reopens with the expected dimensions and alpha.", "troubleshooting": "An export does not save the native project. If the PNG differs, check [delivery](doc:delivery) before overwriting it."}]}
```

A checkerboard means transparency. A native .sxl project preserves editable work; a PNG is a delivery image. Exporting does not save the editable project.

## Choose a starting point {#choose-a-starting-point}

| Your goal | Start here | Continue with |
| --- | --- | --- |
| Paint or composite an image | [Layers](doc:layers) and [painting](doc:painting) | [Bake a background and paint](doc:tutorials#2-turn-a-procedural-layer-into-paintable-pixels) |
| Correct a photo | [Photo workflow](doc:photo) | [Develop exposure alternatives](doc:tutorials#6-develop-an-image-and-export-exposure-alternatives) |
| Build a material from a photo | [PBR maps](doc:pbr) | [Inspect maps before export](doc:tutorials#3-inspect-photo-derived-pbr-maps-before-export) |
| Resize interface artwork | [UI textures](doc:ui-textures), using 32-bit float precision | [Nine-slice exercise](doc:tutorials#1-resize-an-interface-skin-without-stretching-its-corners) |
| Paint a model | [Paint 3D](doc:paint3d) | [UVs and mesh-map baking](doc:uv-baker) |
| Assemble processing operations | [Main image graph](doc:image-graph) | [Functions and execution](doc:automation) |

## Find a complete procedure or reference {#find-a-complete-procedure-or-reference}

[Guided projects](doc:tutorials) contains seven exercises and six editable practice files. [Workspace and navigation](doc:workspace) explains the editors. The reference covers shipped effects/functions, tools, brushes, recorded commands and built-in nodes; user-installed presets may differ.

- [Built-in nodes](doc:builtin-nodes): distinguish image data, per-pixel shaders and explicit execution.
- [Panel and dialog directory](doc:panels): find a control or restore a panel.
- [Settings and updates](doc:settings): language, tablet, history and installation preferences.
- [Asset delivery](doc:delivery): dimensions, channels, precision and receiving applications.
- [Troubleshooting](doc:troubleshooting) and [diagnosis and recovery](doc:recovery): start from the visible symptom.
