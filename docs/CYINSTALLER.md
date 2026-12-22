# CyInstaller in Shaderixel

[English](CYINSTALLER.md) · [Français](CYINSTALLER.fr.md)

Shaderixel 0.1.0-alpha.20261222 uses the published CyInstaller 0.1.1 engine.
The permanent application ID remains `mrmybal.shaderixel`; its public distribution
repository remains [MrMybal/Shaderixel](https://github.com/MrMybal/Shaderixel).
Application and engine versions are independent.

## First migration

<a id="installation-location"></a>

### Installation location and existing copies

The product name, shortcuts and Windows uninstall label are **Shaderixel**.
New user installations default to `%LOCALAPPDATA%\Programs\Shaderixel` on Windows
and `$HOME/.local/opt/Shaderixel` for the Linux `.run`. The parent directory is
unchanged. The wizard permits another writable destination (`--dir` for silent
setup); Program Files is not required. A first install refuses an occupied folder.
The native `.deb` keeps its package-owned `/opt/mrmybal.shaderixel` location.

Existing managed installations keep their recorded path, including the former
`Shaderixel Alpha CyInstaller` directory. To update in place, enable prereleases,
check for updates in Shaderixel and choose **Open CyInstaller**. Save any open
work before confirming the update. After restarting, check the version in
**About Shaderixel**.

To change an installed location, close Shaderixel and its updater, then back up
settings, user libraries, projects and any personal files outside both program
folders. Use that installation's normal uninstaller, retaining configuration and
data (CLI: `_cyinstall/cyinstall uninstall --yes`, with `.exe`
on Windows). Check the intended destination is empty, then run the corrected
offline setup there with the same user scope. Reopen projects and check preferences
before removing the backup. Do not rename installed directories, edit receipts or
registry entries, or invent another suffix to avoid an occupied target. Portable
copies retain their separate supported whole-folder move behavior.

The released manifest explicitly contains `"signing": {"mode":"github"}`.
The configured GitHub repository, HTTPS and SHA-256 provide verification. This
distribution has no Ed25519 signature or private signing key. This is also not
an Authenticode signature: Windows may show its normal unknown-publisher prompt.

The earlier public releases use Inno Setup or an unmanaged ZIP. Close the old
copy and back up projects and libraries outside its program folder. If it occupies
the intended destination, run its verified uninstaller while preserving personal
data and confirm that destination is available before starting the new setup.
Alternatively extract a managed portable ZIP into a separate empty folder.
Keep the backup and trusted previous installer until documents and preferences
are checked. No old uninstaller is launched automatically.

Local Ed25519 CyInstaller test/integration builds were never published as this
application's public release. If one was installed manually, its adopted trust
policy refuses an ordinary downgrade to GitHub mode. Do not remove or edit its
receipt to bypass that policy. Start with a separate fresh managed portable,
preserve the old copy and import its data explicitly. Its local receipt and
updater are independent of an existing installed registration with the same ID.
Do not treat a second installed folder as a parallel trust-policy migration.

After closing both copies, the repository migration tool can copy preferences
without replacing destination files and with a separate fresh backup:

```text
python tools/migrate_cyinstaller.py --from OLD_FOLDER --binding NEW_FOLDER/_cyinstall/app-install.json --backup NEW_EXTERNAL_BACKUP
```

For a new portable copy, add `--from-user-data OLD_USER_LIBRARY_FOLDER` to copy a
chosen legacy library into its local data folder. On Windows the earlier shared
folder is `%LOCALAPPDATA%\Shaderixel`. This import is explicit; extracting a ZIP
does not collect private files from the computer automatically. Existing files
at the destination win, and the source is retained. This tool migrates data,
not trust policies or executable registrations.

## Data and portable copies

Installed Windows paths remain `%APPDATA%\Shaderixel` for configuration and
`%LOCALAPPDATA%\Shaderixel` for user libraries. Cache and logs are under
`%LOCALAPPDATA%\ShaderixelCache` and `%LOCALAPPDATA%\ShaderixelLogs`.

A managed portable copy contains its own `CyInstallerUpdate.exe` (Windows) or
`CyInstallerUpdate` (Linux), `_cyinstall/portable.json` and the engine-generated
relative receipt. Settings, libraries, cache and logs resolve to
`UserData/config`, `UserData/data`, `UserData/cache` and `UserData/logs` inside
**that copy**. The `exports` folder is also preserved by updates and rollback.
Keep the complete directory together when moving it. One portable copy must not
discover another installation by app ID or use another copy's updater.

Linux `.deb` installations live under `/opt/mrmybal.shaderixel`; the application
keeps normal per-user XDG data and never uses package-owned `/etc` or `/var` paths
for personal preferences. A `.run` installation uses its recorded paths. Keep
the installed format when updating. No publisher APT repository is configured;
CyInstaller verifies the GitHub `.deb` and asks APT to install that local file.
See [native Linux requirements](LINUX.md).

## Updates and recovery

Every application update entry uses the local `_cyinstall/cyinstall` and
`cyinstall-ui`, with `.exe` on Windows. The adapter runs `startup`, `check --auto`
or explicit `check`, and `confirm` after successful initialization. Code `103`
requests startup recovery. Errors remain errors, rather than an up-to-date result.

The application's **Open CyInstaller** command starts
`cyinstall-ui update ui --wait-pid PID --relaunch`. **Later** leaves the app
usable. When installation requests closure, the normal save/discard/cancel path
remains active. An unsaved-document cancellation prevents replacement. The engine
relays `--cy-updated-from`, preserves the previous version when available and
supports rollback. Portable rollback and update remain local after relocation.

Ordinary uninstall preserves configuration/data and unmanaged files. A clean
uninstall can remove personal files placed inside the program directory; keep
projects outside it, and explicitly retain configuration/data when appropriate.

## Build releases locally

The shared manifest declares both supported systems and explicit GitHub mode.
`.cyinstaller/engine-lock.json` pins published engine archives and SHA-256 values.
`tools/fetch_cyinstaller.py` verifies archives and extracted executable bytes
before packaging uses them. Access to the private engine repository is needed
only at build time; no credential is stored in the application or its archives.

```text
python tools/fetch_cyinstaller.py --platform win-x64
python .CyDocBuild/build_manual.py
python tools/package.py --source-only-unreal --name Shaderixel-0.1.0-alpha.20261222-windows-x64
python tools/build_cyinstaller.py --package dist/Shaderixel-0.1.0-alpha.20261222-windows-x64
```

On Linux use `tools/build_cyinstaller_linux.py` with the native build and Slang
SDK. It generates `.run`, `.deb`, complete portable ZIP and portable payload.
Build each platform with its own engine; combine compatible assets and regenerate
the shared multi-platform `update.json` with `cyinstall release-manifest`.
Recalculate one `SHA256SUMS.txt` over the final files. Publish complete user-facing
`*-portable.zip` files **and** updater-only `*-portable-payload.zip` files, normal
payloads, engines, setup files, `cyinstaller.json`, `update.json` and checksums.
Build provenance, test reports, credentials and private files are not assets.

Run the following command after copying both release directories to one machine. It checks the input files, rebuilds the shared manifest and writes the checksums in a new directory.

```text
python tools/combine_cyinstaller.py --windows dist/cyinstaller/v0.1.0-alpha.20261222 --linux dist/linux-local --out dist/release-20261222
```

No signing key, `--key`, signing workflow or external verifier is needed. An
already trusted signed release must not be supplied as `--previous` to bypass
the trust downgrade restriction. No GitHub Actions is required for this process.

## Isolated tests

Use dedicated `CYI_SANDBOX`, local test releases and temporary application data.
Test actual generated setups, the normal application update command, two
independent portable copies, relocation, SHA-256 tampering, data preservation,
startup confirmation and available rollback. Test `.deb` through the native
package manager in the existing Linux test environment, without an APT repository.
Do not use personal installations or generate signing keys for GitHub-mode tests.
