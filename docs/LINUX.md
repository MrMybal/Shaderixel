# Native Shaderixel on Linux

[English](LINUX.md) · [Français](LINUX.fr.md)

The native port uses SDL2 for windows and input, Vulkan for rendering, and the same
documents, shaders, business operations, plugins and AI integrations as Windows.
The executables are Shaderixel and ShaderixelCli. Direct3D 12 is Windows only.
Wine is not required.

The public release provides a .run installer, a .deb package and a managed
portable ZIP in explicit GitHub mode, without Ed25519 signatures or signing keys.
HTTPS and SHA-256 verify files from the public Shaderixel repository. See the
[CyInstaller guide](CYINSTALLER.md) for installed and portable data layouts.

## Build

The reference environment is Ubuntu 24.04 x86-64, GCC 13, CMake 3.24+, Python
3.12+, Node.js 22+ and npm. Runtime requires a compatible Vulkan 1.3 driver with
the engine's extensions, including VK_KHR_push_descriptor and VK_EXT_robustness2.
Local tests can use Mesa lavapipe and X11/Xvfb in an existing WSL installation.

~~~sh
sudo apt-get install build-essential cmake ninja-build git pkg-config python3 \
  libsdl2-dev liblcms2-dev libpng-dev libtiff-dev libwebp-dev libheif-dev \
  libfontconfig1-dev libcurl4-openssl-dev libssl-dev libgif-dev \
  mesa-vulkan-drivers vulkan-tools zenity ffmpeg patchelf
~~~

Reuse existing external/ dependencies. For a fresh checkout, prepare the source
dependencies described in the README, preserving any modified checkouts:

~~~sh
git clone -b docking https://github.com/ocornut/imgui external/imgui
git clone https://github.com/nothings/stb external/stb
git clone --depth 1 https://github.com/jpcy/xatlas external/xatlas
git clone --depth 1 https://github.com/ufbx/ufbx external/ufbx
git clone --depth 1 https://github.com/KhronosGroup/Vulkan-Headers external/vulkan-headers
git clone --depth 1 https://github.com/zeux/volk external/volk
python3 tools/fetch_cyui.py
python3 tools/fetch_linux_deps.py
python3 .CyDocBuild/build_manual.py --bootstrap
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DSX_BUILD_UI_TESTS=ON -DSX_BUILD_PROJECT_TESTS=ON \
  -DSX_BUILD_LINUX_TESTS=ON -DSX_BUILD_MCP_TESTS=ON -DSX_BUILD_UPDATE_TESTS=ON
cmake --build build/linux --parallel 3
ctest --test-dir build/linux --output-on-failure
./build/linux/Shaderixel
~~~

fetch_linux_deps.py verifies the SHA-256 values for Slang 2026.19 and bcdec pinned
in cmake/dependencies.json, preserving existing directories. An alternate native
SDK can be selected with -DSLANG_DIR=/path/to/sdk. LibRaw is optional: an
external/LibRaw 0.22.2 checkout enables RAW decoding.

CMake prefers ../CyMCPSDK and links only the MIT CyModelHub::Client library from
../CyModelHub. Select exact source checkouts with SX_CYMCP_SOURCE_DIR and
SX_CYMODELHUB_SOURCE_DIR. Configuration prints their actual revisions;
ShaderixelCli version also reports the MCP SDK revision. For release builds,
use the revisions recorded in cmake/dependencies.json, even if a sibling checkout
has advanced. The port does not modify these shared source checkouts.

## Data and services

Development copies use the standard XDG directories: configuration in
$XDG_CONFIG_HOME/Shaderixel, libraries in $XDG_DATA_HOME/Shaderixel, cache in
$XDG_CACHE_HOME/Shaderixel and logs in $XDG_STATE_HOME/Shaderixel/logs. Unset XDG
variables fall back to their normal locations under $HOME. A .run installation
uses its engine receipt's absolute paths. A .deb keeps per-user XDG paths.
Managed portable copies keep all four categories under their own UserData/.

The Debian package keeps its installed resources read-only. Editable shaders,
brushes and patterns use Shaders/ inside the user's data directory. An update
refreshes unchanged defaults and preserves local edits and additional files.

Unicode paths, spaces and quotes are preserved. Python is launched through an
argument vector; the Linux default is python3, without replacing an interpreter
already saved in settings. CyModelHub owns service discovery, authentication and
model selection. Shared model weights remain read-only, and closing Shaderixel
does not stop the shared service.

Free MCP is the default, without a token or additional SDK restrictions on the
exposed operations. Saved access profiles and preferences remain valid.
The public /.well-known/cymcp endpoint exposes neither tokens nor tools;
/mcp and /v1 retain their separate access policies.

Native plugins declare library.linux in their manifest; script plugins can
declare run_linux. Both native example plugins and the Python example are
included. The Unreal integration uses an editor explicitly selected through
SHADERIXEL_UNREAL_EDITOR or available locally. Its sources are distributed
separately, as on Windows.

## Local installer

Use the pinned published Linux engine. Its archive and executables are verified
by SHA-256 before execution:

~~~sh
python3 tools/fetch_cyinstaller.py --platform linux-x64
python3 tools/build_cyinstaller_linux.py --build-dir build/linux \
  --slang-dir external/slang-linux --out dist/linux-local
~~~

The common manifest enables .run, .deb and portable formats. No publisher APT
repository is added. A .deb update uses the verified GitHub .deb file, installed
locally by APT. Retain the installed package format when updating.

The script stages ELF binaries with relative RPATHs and bundles ordinary shared
libraries, setting each bundled library's search path to $ORIGIN. The system
provides glibc, the C++ runtime, the display server and graphics driver.
Resources, plugins, SDK/Unreal sources, examples, the offline manual and license
notices are included. The installer, payloads, engine, manifests, portable
archives and SHA-256 list are produced locally, without Ed25519 signatures.

The .run setup provides a graphical wizard and accepts
--silent --dir /path/to/installation. Per-user installation needs no administrator
rights. Zenity provides application file dialogs; FFmpeg provides MP4 export.
Both remain system prerequisites.

Normal uninstall preserves settings, libraries and user-added files. The --clean
option also removes remaining files inside the installation directory;
--keep config,data preserves those external data categories. Keep personal
projects outside the executable directory when performing a complete cleanup.
For a portable copy, keep UserData and exports with that copy, and back them up
before deleting its entire folder.

## Repeat isolated validation

Install xvfb, python3-pil and the dependencies above. Use a GitHub-mode test
release with an isolated profile and no generated signing key:

~~~sh
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/mcp/test_shaderixel_mcp.py build/linux --backend vulkan
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/mcp/test_shaderixel_controls.py build/linux --backend vulkan
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/test_cyinstaller_linux.py \
  --release dist/linux-test --engine-dir .cyinstaller/.cache/linux-x64 --output build/installer-results.json
~~~

For integration tests against a real ModelHub service, build it separately and
configure SX_BUILD_MODELHUB_TESTS=ON and
SX_CYMODELHUB_TEST_SERVICE=/path/to/CyModelHubService. Python doubles exercise
ONNX-path transport and mask application, rather than neural inference.
Temporary Linux catalogues use ephemeral ports: SDK 0.7.5 enables SO_REUSEPORT,
so concurrent isolated profiles must not reuse the service's fixed port.
Network discovery remains CyMCPHub's responsibility.

## Port limitations

- Linux tablet pressure, tilt and eraser support is not implemented. Mouse input
  works; saved Windows Ink/Wintab preferences are retained.
- Supply a monitor ICC profile explicitly through SX_MONITOR_ICC; automatic
  monitor-profile detection is not implemented.
- Resave old v1 XPRESS projects on Windows. Formats v2 through v4 are portable. Keep a copy before saving embedded maps or vertex colors in v4 if you still use older versions.
- WSL/Xvfb validation does not establish hardware GPU, Wayland, tablet or Unreal
  Editor compatibility, or real neural inference. Full HEIC/AVIF and RAW validation
  still requires representative files.
- This is the first public native Linux release. To validate upgrade and rollback,
  build two distinct local application versions and use the isolated
  tools/test_cyinstaller_portable.py acceptance test.
