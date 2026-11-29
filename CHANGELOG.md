# Changelog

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
