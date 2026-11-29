# CyModelHub dans Shaderixel

## Sources et compilation

L'intégration suit le mécanisme déjà utilisé pour CyMCPSDK : sous-projet CMake,
sources locales voisines en priorité et révision Git fixée en secours. Le verrou
est `bda477b76f563fef6b02213fe630a87530399c9f`. `SX_CYMODELHUB_SOURCE_DIR`
permet de choisir un autre checkout sans modifier celui d'un autre projet.

Le développement local utilise `D:/_Project/CyModelHub`, HEAD `bda477b…`, avec les
modifications préexistantes de ce dépôt (version de travail 0.1.3 ; le commit seul
annonce 0.1.2). Elles ont été conservées, sans checkout, commit ni écriture dans
CyModelHub. Le fichier généré `generated/ShaderixelModelHubSources.txt` donne la
révision marquée `-dirty` et les SHA-256 des sources effectivement configurées.

Seuls `CyModelHub::Client` et son support MIT sont compilés. Service, CLI, relais
MCP, interface CyUI et tests CyModelHub sont désactivés. Aucun SDK supplémentaire
n'est téléchargé pour le client. Les deux copies de nlohmann/json utilisées par
les projets sont en 3.12.0. Les deux backends Shaderixel lient la cible cliente ;
les exécutables CyModelHub ne sont pas livrés avec Shaderixel. Leurs notices MIT
et nlohmann sont copiées dans `licences/cymodelhub/`.

## Utilisation

Les panneaux Assistant IA et Génération IA proposent **Modèles partagés
(CyModelHub)** : catalogue paginé, recherche, résolution, état et copie du chemin
prêt. Une entrée ONNX peut être contrôlée puis mémorisée pour Sélection > Sujet.
Le choix est enregistré par identifiant, sans écraser les réglages ComfyUI ou des
fournisseurs. Un choix absent n'est pas remplacé par un modèle ressemblant.

Le réglage `ai.modelHubService` est facultatif. Vide, il laisse `cymodelhub::Client`
gérer adresse, port, jeton et démarrage, y compris `CYMODELHUB_SERVICE`. Aucun
fichier de connexion ni jeton n'est lu par Shaderixel lui-même. Une indisponibilité
affiche une erreur et le lien cliquable vers le
[setup officiel](https://github.com/MrMybal/CyModelHub/releases/latest).

Le moteur de sujet existant attend `isnet-general-use.onnx`. La demande stricte
porte sur le fichier, le format ONNX et les empreintes enregistrées ; les modèles
jamais vérifiés passent par `verify()` puis un nouveau `check()`. Seul un résultat
`ready` fournit `entry` (ou `path`) au moteur. Une vérification enregistrée sans
empreinte de référence amont prouve les octets locaux contrôlés, pas leur origine.

Le helper rembg conserve la classe de session ISNet et son traitement de masque ;
il remplace uniquement son hook de téléchargement par le chemin partagé fourni
en `--model-path`. Il n'écrit, ne copie et ne supprime aucun poids. Les PNG d'entrée
et de masque restent des fichiers temporaires distincts des modèles partagés.
Les contrats utilisés sont ceux de
[BaseSession](https://github.com/danielgatis/rembg/blob/main/rembg/sessions/base.py)
et du [registre des sessions](https://github.com/danielgatis/rembg/blob/main/rembg/sessions/__init__.py).

La commande existante d'installation installe les composants Python avec pip,
puis délègue les poids à `install()`/`wait()`. Une demande simultanée rejoint la
tâche du Hub. À la fermeture, l'application abandonne son attente et son propre
ticket d'installation ; elle n'arrête jamais le service commun. Catalogue,
résolution, vérification et installation se font sur des workers, jamais dans les
callbacks ImGui. Un travail de segmentation abandonné conserve ses propres données.

ComfyUI continue à recevoir les noms de checkpoints de son serveur ; il n'accepte
pas automatiquement les chemins locaux de Shaderixel. Les fournisseurs de chat
et d'images restent leurs moteurs habituels. Cette intégration n'ajoute pas de
runtime local pour tous les formats du catalogue.

## Vérification locale

Activez `SX_BUILD_MODELHUB_TESTS=ON`. Le service déjà compilé est indiqué par
`SX_CYMODELHUB_TEST_SERVICE` ; Shaderixel ne le recompile pas.

- `shaderixel_modelhub` démarre le vrai service dans un profil temporaire et
  redirige HOME/USERPROFILE, Hugging Face et Ollama vers des dossiers de test.
  Catalogue, modèle fictif, chemin Unicode partagé en lecture seule, modèle
  absent, choix enregistré absent, service indisponible avec lien officiel et
  service encore actif après la sortie du client sont contrôlés.
- L'installation utilise un serveur HTTP de boucle locale et des octets fictifs.
  Deux demandeurs récupèrent le même chemin et un seul transfert de poids ; la
  requête de métadonnées `Range: bytes=0-0` est comptée séparément.
- `shaderixel_subject_shared_path` remplace rembg/ONNX Runtime par des doubles
  afin de vérifier le passage du chemin exact, sans téléchargement ni copie.
  Ce contrôle n'est pas une inférence neuronale.

Le Python de cette machine n'a pas rembg installé ; les tests ne téléchargent
aucun poids réel. L'inférence réelle ISNet avec le Python choisi par l'utilisateur
reste à exercer. Les anciens livrables signés ne sont pas régénérés ; le staging
CyInstaller rafraîchit le helper Python, les traductions et les notices du client.
Aucun workflow, push ou accès aux modèles personnels n'est utilisé pour les tests.

## Résultats du 27 novembre 2026

- Compilation Release de Shaderixel D3D12/Vulkan, CLI et sondes de test réussie.
  CMake confirme que les trois options `CYMODELHUB_BUILD_SERVICE/APP/TESTS` sont OFF.
- CTest : **4/4** (export de textures, interactions CyUI sur 20 configurations,
  client CyModelHub réel isolé et frontière de chargement du modèle partagé).
- Interface native : **4/4**. Le modèle fictif est choisi et mémorisé, son chemin
  Unicode est reçu par Python et le masque est appliqué sur D3D12 et Vulkan.
  Les autres parcours couvrent le modèle absent et le service indisponible, avec
  le bouton du setup officiel. La fermeture normale laisse le service actif.
  Le client/service et le GPU sont réels ; seule l'inférence rembg/ORT est simulée.
- Régressions MCP/CLI/chat : cinq configurations d'accès sur chaque backend,
  Free sans jeton, profils protégés, appels métier et chat avec fournisseur local
  simulé. CyMCPHub identifie Shaderixel dans les dix configurations.
- Le staging CyInstaller a été exécuté avec un ancien contenu fictif : le helper
  partagé, les traductions et les deux notices MIT correspondent aux sources et
  au build courants. Aucun setup n'a été construit ou signé.
- Le manuel bilingue valide 956 références par langue et 2 216 pages. Les scripts
  Python passent l'analyse syntaxique. Les six empreintes de sources CyModelHub
  correspondent encore à celles de la configuration après les tests.

Les journaux, captures, résultats JSON et la provenance sont conservés dans
`build/CyModelHubIntegration/`. Les exécutables de validation sont dans
`%TEMP%/Shaderixel-CyUI130-20261127` (cache réutilisé pour cette intégration).

## Fichiers de cette intégration

- Build : `CMakeLists.txt`, `cmake/CyModelHub.cmake`, `cmake/dependencies.json`.
- Client et réglages : `src/ai/ModelHub.h`, `src/ai/ModelHub.cpp`,
  `src/ai/Bridge.h`, `src/ai/Bridge.cpp`.
- Interface et chargement : `src/ui/ModelHub.cpp`, `src/ui/AiPanel.cpp`,
  `src/ui/App.h`, `src/ui/App.cpp`, `src/ui/SelectSubject.cpp`, `src/ui/Tools.cpp`,
  `tools/ai/segment.py`, `library/lang/en.json`.
- Tests : `tests/ModelHub.cpp`, `tests/test_subject_shared_path.py`,
  `tools/test_modelhub.py`, `tools/test_modelhub_ui.py`.
- Distribution : `tools/package.py`, `tools/build_cyinstaller.py`.
- Documentation : `README.md`, `README.fr.md`, `docs/CYMODELHUB.fr.md`,
  `.CyDocBuild/manual/en/15_ai.md`, `.CyDocBuild/manual/fr/15_ai.md`,
  `.CyDocBuild/locales/panels.json`, `.CyDocBuild/locales/revisions.json`.
  Les sorties suivies du générateur sont `src/ui/ManualRoutes.h` et
  `.CyDocBuild/internal/coverage.json` ; le lecteur complet reste hors Git.

Les changements SDK, CyUI et CyInstaller antérieurs sont conservés.
