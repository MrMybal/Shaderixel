# Shaderixel Linux natif

[English](LINUX.md) · [Français](LINUX.fr.md)

Le port utilise SDL2 pour la fenêtre et les entrées, Vulkan pour le rendu et les
mêmes documents, shaders, commandes métier, plugins et intégrations IA que Windows.
Les exécutables s'appellent `Shaderixel` et `ShaderixelCli`. D3D12 reste propre à
Windows. Ce port ne nécessite pas Wine.

La release publique propose `.run`, `.deb` et ZIP portable géré en **mode GitHub**
explicite, sans signature Ed25519 ni clé de signature. HTTPS et SHA-256 vérifient
les fichiers du dépôt public Shaderixel. Les données installées et portables
sont décrites dans le [guide CyInstaller](CYINSTALLER.fr.md).

## Compiler

Environnement de référence : Ubuntu 24.04 x86-64, GCC 13, CMake 3.24+, Python 3.12+,
Node.js 22+ et npm. L'exécution demande un pilote Vulkan 1.3 avec les extensions
utilisées par le moteur (`VK_KHR_push_descriptor`, `VK_EXT_robustness2`). Les essais locaux peuvent utiliser Mesa llvmpipe et X11/Xvfb dans le WSL existant.

```sh
sudo apt-get install build-essential cmake ninja-build git pkg-config python3 \
  libsdl2-dev liblcms2-dev libpng-dev libtiff-dev libwebp-dev libheif-dev \
  libfontconfig1-dev libcurl4-openssl-dev libssl-dev libgif-dev \
  mesa-vulkan-drivers vulkan-tools zenity ffmpeg patchelf
```

Utiliser les sources `external/` déjà présentes. Pour un checkout neuf, préparer
les mêmes dépendances sources que dans le README, sans remplacer un checkout
modifié :

```sh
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
```

`fetch_linux_deps.py` vérifie les SHA-256 du SDK Slang 2026.19 et du décodeur BC
bcdec, fixés dans `cmake/dependencies.json`. Il préserve les dossiers existants.
Un autre SDK natif peut être fourni avec `-DSLANG_DIR=/chemin/sdk`. LibRaw reste
optionnel : le checkout `external/LibRaw` 0.22.2 active le décodage RAW.

CMake compile CyMCPSDK depuis `../CyMCPSDK` en priorité et ne lie que le client
MIT `CyModelHub::Client` du sous-projet `../CyModelHub`. Les réglages
`SX_CYMCP_SOURCE_DIR` et `SX_CYMODELHUB_SOURCE_DIR` permettent de choisir les
sources explicitement. Les révisions réellement utilisées sont affichées lors
de la configuration ; `ShaderixelCli version` donne aussi celle du SDK MCP.
Les sources de ces dépendances partagées ne sont pas modifiées par le port.

## Données et services

Une copie de développement utilise les répertoires XDG : configuration dans
`$XDG_CONFIG_HOME/Shaderixel`, bibliothèques dans `$XDG_DATA_HOME/Shaderixel`, cache
dans `$XDG_CACHE_HOME/Shaderixel` et journaux dans
`$XDG_STATE_HOME/Shaderixel/logs`. Les valeurs XDG absentes suivent leurs valeurs
usuelles sous `$HOME`. Une installation CyInstaller utilise les chemins de son
reçu `_cyinstall/app-install.json` ; ses données sont donc indépendantes du dossier
des exécutables.

Le paquet Debian garde ses ressources installées en lecture seule. Les shaders,
pinceaux et motifs éditables utilisent Shaders/ dans les données de l’utilisateur.
Une mise à jour renouvelle les fichiers par défaut restés intacts et préserve les
modifications locales ainsi que les fichiers ajoutés.

Les chemins Unicode, espaces et guillemets sont conservés. Le moteur IA lance
Python par un vecteur d'arguments ; son défaut Linux est `python3`, sans modifier
un interpréteur déjà enregistré. CyModelHub choisit son service, son adresse,
son authentification et ses modèles. Les poids partagés restent en lecture seule
et le service reste actif à la fermeture de Shaderixel.

Le profil MCP Free est le défaut, sans jeton ni restrictions supplémentaires du
SDK sur les opérations exposées. Les autres profils et préférences enregistrées
sont conservés. `/.well-known/cymcp` reste public sans divulguer le jeton ni les
outils ; `/mcp` et `/v1` conservent leurs droits distincts.

Les plugins natifs déclarent `library.linux` dans leur manifeste, et les scripts
peuvent fournir `run_linux`. Les deux plugins C++ et le plugin Python d'exemple
sont distribués. L'intégration Unreal utilise un éditeur fourni explicitement
par `SHADERIXEL_UNREAL_EDITOR` ou disponible localement ; ses sources restent
fournies séparément, comme sous Windows.

## Installateur local

Utilisez le moteur Linux publié et épinglé, dont l’archive et les exécutables
sont vérifiés par SHA-256 avant exécution :

```sh
python3 tools/fetch_cyinstaller.py --platform linux-x64
python3 tools/build_cyinstaller_linux.py --build-dir build/linux \
  --slang-dir external/slang-linux --out dist/linux-local
```

Le manifeste commun active le `.run`, le `.deb` et le portable. Aucun dépôt APT
éditeur n’est ajouté. Une installation `.deb` se met à jour depuis le `.deb`
GitHub vérifié, installé localement par APT ; gardez le même format installé.

Le script installe les ELF avec un RPATH relatif, embarque leurs bibliothèques
ordinaires et règle chaque bibliothèque sur `$ORIGIN`. Il conserve la glibc,
le runtime C++, le serveur d'affichage et le pilote graphique du système.
Les ressources, plugins, sources SDK/Unreal, exemples, manuel et notices sont
inclus. Le setup hors ligne `.run`, le ZIP, le moteur, le manifeste de mise à jour,
les archives portables et les SHA-256 sont produits localement, sans signature Ed25519.

Le setup ouvre son assistant avec un affichage graphique et accepte aussi
`--silent --dir /chemin/installation`. Le mode utilisateur n'exige pas de droits
administrateur. Zenity sert aux dialogues de fichiers de l'application et FFmpeg
à l'export MP4 ; ces deux programmes restent des prérequis du système.

Une désinstallation normale conserve configuration, bibliothèques et fichiers
ajoutés par l'utilisateur. Une désinstallation `--clean` efface aussi les fichiers
restants dans le dossier d'installation ; `--keep config,data` conserve les deux
catégories de données externes. Toujours enregistrer ses projets personnels hors
du dossier des exécutables pour les conserver lors d'un nettoyage complet.

## Rejouer la validation isolée

Installer `xvfb`, `python3-pil` et les prérequis ci-dessus. Utiliser une release
fabriquée en mode GitHub, avec un profil de test isolé et sans génération de clé :

```sh
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/mcp/test_shaderixel_mcp.py build/linux --backend vulkan
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/mcp/test_shaderixel_controls.py build/linux --backend vulkan
SDL_VIDEODRIVER=x11 xvfb-run -a python3 tools/test_cyinstaller_linux.py \
  --release dist/linux-test --engine-dir .cyinstaller/.cache/linux-x64 --output build/installer-results.json
```

Pour le vrai service CyModelHub de test, compiler celui-ci séparément, puis
configurer `SX_BUILD_MODELHUB_TESTS=ON` et
`SX_CYMODELHUB_TEST_SERVICE=/chemin/CyModelHubService`. Les doubles Python testent
le transport du chemin ONNX et l'application du masque, pas l'inférence neuronale.
Les catalogues temporaires Linux utilisent des ports éphémères : le listener du
SDK 0.7.5 utilise `SO_REUSEPORT`, ce qui rend le port fixe du service impropre à
plusieurs profils isolés simultanés. Aucun scanner de ports n'est ajouté à
Shaderixel ; la découverte réseau reste le rôle de CyMCPHub.

## Limites du port

- Pression, inclinaison et gomme des tablettes Linux non implémentées ; la souris
  fonctionne et les choix Windows Ink/Wintab enregistrés sont conservés.
- Profil ICC du moniteur fourni explicitement par `SX_MONITOR_ICC` ; détection
  automatique du profil d'écran non implémentée.
- Les anciens projets v1 XPRESS doivent être réenregistrés sous Windows. Les
  formats v2 à v4 sont portables. Si vous utilisez encore une ancienne version, gardez une copie avant d’enregistrer des cartes intégrées ou des couleurs de sommets en v4.
- Pas de validation matérielle d'un GPU, de Wayland, d'une tablette, d'Unreal
  Editor ni de vraie inférence IA dans WSL/Xvfb. Les décodeurs HEIC/AVIF et RAW
  demandent encore des fichiers représentatifs pour une validation complète.
- Cette version est la première release Linux native publique. Pour valider une
  montée de version et un retour arrière, compiler deux versions locales distinctes
  et utiliser le test isolé tools/test_cyinstaller_portable.py.
