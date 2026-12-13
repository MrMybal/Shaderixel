---
id: effect-editor
title: Visual effect graph and shader editor
description: Effect Editor builds one effect using per-pixel math, sampling, color and procedural nodes.
section: Handbook
order: 9
parent: authoring
revision: cf055f1e4d44b361
---

Effect Editor builds one effect using per-pixel math, sampling, color and procedural nodes. The result compiles to shader code. The main graph assembles complete effects and images.

```image
{"id": "effect-graph", "src": "assets/manual/effect_graph_en.png", "alt": "Visual effect editor with connected calculations and live preview.", "controls": "minimal"}
```

## Modify an effect {#modify-an-effect}

Select an effect and choose Modify a copy (graph) when an editable graph is available. Supplied effects are protected; a copy preserves the original.

Connect the calculation to the effect output. Expose parameters with units and useful defaults. Inspect the preview and compiler messages. Missing inputs or compiler errors can prevent a result.

HLSL/Slang source editing is also available. Ctrl+Enter compiles in the applicable code editor. File > Import HLSL Effect imports annotated source.

## Effect kinds {#effect-kinds}

- Filter: reads an image and processes it.
- Draw / generator: creates content without an image input.
- Blend: combines background, foreground and mask.

The .slang filename is the stable identifier. Renaming it can break saved references even if its displayed label is unchanged.

## Sampling and export {#sampling-and-export}

Shaders reading neighboring pixels must declare a halo: fixed radius, parameter-dependent radius or full-image support. Otherwise tiled rendering can differ from the preview.

Use appropriate alpha conventions when resampling edges. Inspect transparency and full-scale output.

In **Export to an Unreal material**, choose **Unlit translucent** to retain emissive color and opacity, or **Opaque PBR · Base color** to light the graph’s RGB output and ignore alpha.

**Opaque PBR · Coating** expects three masks in the graph output. Red controls wear, green controls deposits and blue controls grain. If a downstream effect reads this output on its first input and exposes Paint, Alloy and Oxide colors, select it to transfer its palette. Only those three values are used. In Unreal, setting VertexWear to 1 masks wear with the red vertex channel. At 0, vertex colors are ignored.

Enter paths to textures already imported into Unreal, such as `/Game/Textures/T_Patina`. Coating inputs use linear masks with Masks compression and Wrap on both axes. DetailNormal expects a DirectX tangent-space normal map with Normalmap compression. An empty field uses an engine texture. The script does not copy pixels from the document.

Run the Python file in Unreal Editor with Python Editor Script and Editor Scripting Utilities enabled. In PBR mode, keep the same parent and change the instance name to create a variant. **Transfer values only** lets you use an existing opaque Default Lit parent with matching parameter names and types. Only the named instance receives the graph settings and selected palette. After changing the parent’s wiring or textures, choose new names for both parent and instance.

[Authoring effects and reusable presets](doc:authoring)
[Color, precision and data maps](doc:color)

[Step-by-step shader, blend and brush authoring](doc:shader-authoring)
[All 96 registered shader operations](doc:builtin-nodes)
