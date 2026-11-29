---
id: settings
title: Settings, workspaces and updates
description: Shaderixel keeps document settings, application preferences and library resources in different places.
section: Handbook
order: 38
parent: workspace
revision: cfdb93054b9a71d3
---

Shaderixel keeps document settings, application preferences and library resources in different places. Saving a project does not copy every application preference or external asset.

## Interface and reading {#interface-and-reading}

View > Language selects the interface language; a fresh configuration defaults to English. View > Theme selects the palette and comfortable/compact density. Application help links use the interface language. The CyDoc language selector can switch English/French independently, and browser zoom changes reading size without changing the editor scale. Reading positions and bookmarks use local storage when available.

Window controls dockable panels and saved workspaces. Show the Painting group for brushes, 3D for material/render work and AI for provider settings. A panel can be open but hidden behind another tab. Restore the appropriate tab or workspace before assuming it has closed. Panel filters also hide matching controls until cleared.

## History memory {#history-memory}

The History memory controls have three budgets: recent edits kept on the GPU for fast undo, maximum GPU history, and compressed older history in system RAM. Auto derives budgets from available hardware. Disable Auto on a row to enter a manual budget; limits are shown in GB and saved as application settings.

Reducing these budgets can discard old undo steps. They are not a disk backup system. Keep saved native versions before large changes, and do not assign all VRAM to history: document surfaces, shader intermediates, brushes and renders need memory too.

## Tablet and numeric controls {#tablet-and-numeric-controls}

Tablet controls select Windows Ink or Wintab and the pressure response curve. If Wintab cannot initialize, Shaderixel uses Windows Ink. Test pressure with the actual device; a shader can ignore channels even when the device supplies them. Dot and comma decimals are accepted in editable floating-point controls. Integer controls stay integer, and disabled controls cannot be edited.

## AI and local bridge {#ai-and-local-bridge}

In AI Assistant, select a chat provider and model. The local MCP server, its permissions and saved conversations have their own controls. The image provider and ComfyUI each keep their own connection and generation settings.

In MCP server, select the access profile. Free is the default and uses the local address alone. Local controlled uses the address and checks editing and file access permissions. Token only requires a Bearer token and allows all exposed operations. Protected requires a token and checks both permissions. The controlled profiles apply file access permission to generic menu and input automation, because either can open a file command.

When an API-key field asks for an environment variable, enter its name and set its value in the environment used to launch Shaderixel. Keep the value out of exported workflows, filenames and screenshots.

## Saved files and user libraries {#saved-files-and-user-libraries}

- shaderixel_settings.json stores interface, tablet, history and AI preferences in the active configuration directory. Settings writes use a temporary file before replacement.
- shaderixel_layout_v12.ini and layouts/ in that directory store docking and named workspaces.
- shaderixel.log is in the active log directory. Use the log for the installation you are diagnosing.
- A CyInstaller installation uses its recorded configuration, data, cache and log paths. The standard Windows setup uses %APPDATA%\Shaderixel for configuration, %LOCALAPPDATA%\Shaderixel for data, and %LOCALAPPDATA%\ShaderixelCache and %LOCALAPPDATA%\ShaderixelLogs for cache and logs. User Functions, Templates, SmartMaterials and Plugins are under the data directory.
- A Windows development or legacy portable copy keeps configuration and logs beside the executable, with user data under %LOCALAPPDATA%\Shaderixel. Native Linux development builds use XDG configuration, data, cache and state directories.
- Managed portable copies resolve configuration, data, cache and logs under UserData/ in their own folder, even after moving it. A .deb installation keeps the normal per-user XDG directories.
- CyInstaller manages its download cache and update preferences; the former Shaderixel Updates folder is not the current installation workflow.

Before transferring or resetting settings, close the app and copy the existing files somewhere safe. Preserve user libraries separately. Rename a backed-up layout/settings file to start fresh, then restore only what is needed. Resetting layout does not repair a document graph or missing source asset.

## Update states {#update-states}

1. Open Help > Check for updates. Startup checking and prerelease preferences are available in this panel.
2. Check now asks the installed CyInstaller engine to inspect the configured update channel. An up-to-date result differs from a connection or signature error.
3. Choose Open CyInstaller to continue in its update window. The engine handles download, verification, installation and rollback; choosing Later lets you keep working.
4. When CyInstaller requests closure, save open documents normally. The save/discard/cancel dialog remains available; Cancel keeps the editor open.
5. Complete the installation and check the version in About. If startup recovery is required, follow the CyInstaller recovery window.

Each managed portable copy uses its own _cyinstall/ engine and updates independently. The GitHub verification mode uses the configured public repository, HTTPS and SHA-256 without an Ed25519 signature. An older Inno Setup installation or unmanaged portable copy needs a fresh setup/extraction in a separate empty directory and explicit preference migration. An existing Ed25519/root-trusted CyInstaller installation refuses an ordinary update to GitHub mode; keep its data and use a separate fresh installation. Startup checking does not authorize an unattended installation. An offline machine can keep its current version and retry later.

[Troubleshooting and recovery](doc:recovery)
[AI configuration](doc:ai)
[Panel directory](doc:panels)
