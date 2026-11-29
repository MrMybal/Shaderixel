---
id: troubleshooting
title: Troubleshooting, updates and support
description: Resolve a blank preview, ineffective stroke, shader error, AI preview or update failure.
section: Help
order: 400
revision: bc3b32297476b65e
---

Start from the visible symptom, make the smallest check, then verify the result before changing more settings. Save an editable copy first. For the full diagnostic sequence, use [recovery and performance](doc:recovery).

## Blank image or missing controls {#blank-image-or-missing-controls}

| Symptom | Check and remedy | Success looks like |
| --- | --- | --- |
| Canvas is a checkerboard | Select Final Image; inspect layer visibility, opacity, mask and clipping. In Graph, connect a nonempty image to Output. | The expected composite appears. |
| A function opens without an image | A .sxfn inserts a node; open the complete .sxl [practice project](doc:tutorials) instead. | The project includes a connected source and Output. |
| Parameters or resources disappeared | Clear the panel filter; show its tab from Window. | The selected object's controls return. |

[Follow the blank-result diagnostic](doc:recovery#empty-or-unexpected-image).

## Painting and shader problems {#painting-and-shader-problems}

If a stroke has no effect, check that the target is unlocked and paintable, select its image thumbnail rather than its mask, clear unintended selections and check brush opacity. Use a new pixel layer or bake procedural content when needed. Success is a visible stroke on the intended target; undo that test stroke if unwanted.

For a shader error, open Edit > Shader Errors and inspect shaderixel.log. Restore a missing effect or texture and correct the reported source/type error before comparing output. Renaming a shader file does not repair old references. Check halo metadata for neighbor sampling and float precision for numeric fields. See [shader and resource diagnosis](doc:recovery#shader-compilation-or-missing-resources).

## AI and updates {#ai-and-updates}

If AI still shows the input, check the server address, installed model and API workflow, then run the execution event and inspect its status. Success is a completed retained result; a live input preview is not proof of generation. See [AI configuration](doc:ai).

Help > Check for updates uses the installed CyInstaller engine. Read the reported connection or verification error before retrying. Cancel leaves unsaved work open. For Inno Setup or an older unmanaged portable, use a fresh setup/extraction and explicit preference migration. A managed portable updates through its own engine. A trust-policy refusal on an Ed25519/root installation requires a separate fresh installation; it is not a network error. See [update states and migration](doc:settings#update-states).

## Support and offline help {#support-and-offline-help}

Keep the complete Documentation/ directory beside the executable, including Documentation.html and DocData/. If the reader or media is missing, repair or reinstall the package. Reading needs no Internet connection, Node.js or server. If search seems empty, clear its content and language filters. Bookmarks and notes depend on the browser's local storage policy.

If the problem persists, report the application version, D3D12/Vulkan backend, GPU/driver, exact steps, expected/actual result and a minimal project. Review logs and screenshots for private content before sharing. Use the [Shaderixel repository](https://github.com/MrMybal/Shaderixel).

[Getting started](doc:getting-started) · [Detailed diagnosis and recovery](doc:recovery) · [Settings](doc:settings)
