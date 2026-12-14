# Assistant, CLI et MCP dans Shaderixel

Le panneau **Assistant IA**, `ShaderixelCli.exe` et le serveur MCP utilisent les mêmes opérations. Les appels portant sur le document, ses calques ou le rendu s’exécutent sur le thread principal de l’instance ouverte.

## Chat intégré

Ouvre **Assistant IA**, choisis un fournisseur et un modèle, puis clique sur **Connecter ou reprendre**. **Détecter les fournisseurs** recherche les exécutables, variables de connexion et serveurs de modèles locaux disponibles. Tu peux aussi saisir l’adresse du fournisseur et le nom de la variable d’environnement qui contient sa clé. Les réglages d’assistant et de génération d’images sont indépendants.

Codex utilise son app-server et les outils dynamiques du SDK. Les connecteurs API OpenAI, Anthropic et OpenRouter, ainsi qu’Ollama, LM Studio, llama.cpp et les API compatibles OpenAI, reçoivent les outils via leur protocole de fonctions. Le modèle choisi doit prendre en charge les appels d’outils. Claude Code reçoit l’adresse MCP locale et utilise sa connexion native. Les fournisseurs et modèles externes nécessitent leur propre accès. Shaderixel compile le SDK sans gestionnaire de modèles ni téléchargement de runtime.

Les réponses arrivent progressivement. **Annuler la requête** interrompt la génération et les appels en attente. Les opérations déjà appliquées restent dans l’historique du document et peuvent être annulées avec les commandes habituelles. **Joindre un fichier** charge un fichier choisi explicitement, selon les formats acceptés par le fournisseur. Le contrôle **Fenêtre de contexte** limite les messages envoyés aux API qui laissent Shaderixel gérer l’historique. Le SDK conserve les instructions système, le tour courant et l’ordre des appels et de leurs résultats. Les agents CLI gèrent leur propre contexte.

Avec **Conserver l’historique local**, Shaderixel conserve les conversations au format privé du SDK dans `%LOCALAPPDATA%\Shaderixel\Mcp\conversations`. **Connecter ou reprendre** recharge la dernière conversation pour le fournisseur et l’adresse choisis. **Nouvelle conversation** ouvre un nouveau fil pour ce profil. Les anciennes conversations du compagnon Python n’étaient pas enregistrées par Shaderixel dans ce format et leurs fichiers externes sont préservés.

## Terminal et client MCP

Démarre le **Serveur MCP** dans **Assistant IA** ou lance `Shaderixel.exe --mcp` (ou `ShaderixelVk.exe --mcp`). L’option de test `--ai-test` démarre également le serveur en appliquant le profil configuré.

```powershell
.\ShaderixelCli.exe --help
.\ShaderixelCli.exe version
.\ShaderixelCli.exe instances
.\ShaderixelCli.exe list
.\ShaderixelCli.exe describe shaderixel.layer_add
'{"kind":"pixel","name":"Retouche"}' | .\ShaderixelCli.exe invoke shaderixel.layer_add -
.\ShaderixelCli.exe invoke shaderixel.document_info
```

Le CLI est un exécutable console. L’aide, la version et la recherche d’instances sont utilisables sans démarrer l’interface. Les opérations métier pilotent une instance équipée du moteur de rendu et n’ouvrent pas une nouvelle fenêtre. S’il existe plusieurs instances, ajoute `--instance PID` avant la commande. `--connection CHEMIN` permet de choisir un descripteur local précis. `invoke` accepte du JSON en argument, un fichier `@CHEMIN`, ou `-` pour lire stdin. Le résultat JSON va sur stdout et les erreurs JSON sur stderr. Le code `0` indique le succès, `2` une syntaxe ou un JSON invalide et `1` une autre erreur, par exemple un refus de droit ou une instance indisponible.

Le serveur écoute sur `127.0.0.1`. Il expose MCP Streamable HTTP sur `/mcp` et l’API JSON du CLI sur `/v1`. **Copier la configuration MCP** fournit l’URL et ajoute un en-tête `Authorization` quand le profil exige un jeton. Le descripteur privé `%LOCALAPPDATA%\Shaderixel\Mcp\instance-PID.json` permet au CLI de choisir l’instance et de lire son jeton quand il existe. `SHADERIXEL_MCP_STATE_DIR` permet aux intégrateurs et aux tests de choisir un autre dossier d’état absolu. Les requêtes comportant un en-tête `Origin` sont refusées.

Le même serveur publie `GET /.well-known/cymcp` sans jeton dans tous les profils. Cette annonce contient uniquement `protocol: "mcp"`, `name: "Shaderixel"`, la version du serveur MCP (celle du SDK), `path: "/mcp"` et `requiresToken` selon le profil actif. Elle ne contient ni secrets ni catalogue d’outils et n’est pas mise en cache. CyMCPHub gère le scan des ports et peut identifier un serveur protégé avant authentification. `/mcp` utilise son handler MCP dédié ; l’API `/v1` conserve les droits du profil et ses commandes existantes.

| Profil MCP | Connexion | Opérations |
| --- | --- | --- |
| Free (par défaut) | Adresse seule | Toutes les opérations exposées |
| Local contrôlé | Adresse seule | Selon les autorisations du panneau |
| Jeton seul | Jeton Bearer | Toutes les opérations exposées |
| Protégé | Jeton Bearer | Selon les autorisations du panneau |

Les configurations sans profil explicite utilisent Free. Le serveur est activé depuis le panneau, au démarrage automatique si l’option est cochée, ou avec `--mcp`. En Free, tout client local qui connaît l’adresse peut appeler les opérations. Changer de profil redémarre le serveur s’il tourne. Recopie alors sa configuration dans les clients connectés.

### Opérations et autorisations

`list` conserve le catalogue complet du CLI. Avec la découverte à la demande, `tools/list` MCP et le chat reçoivent cinq outils de gateway, ou six avec Code Mode. `cy_tools_search` recherche toutes les fonctions et leurs descriptions ; `cy_tools_describe` charge seulement le schéma choisi et `cy_tools_call` appelle l’opération. `describe NOM` reste disponible dans le CLI. Les opérations couvrent documents, calques, filtres, graphes, sélection, pinceau, tracés, rendu, interface et Paint 3D. Les noms par domaine (`document.info`, `layer.add`, `paint3d.stroke`, `ui.state`, `history.undo`, `render.image`) complètent les noms historiques `shaderixel.*`, avec les mêmes schémas et droits. Les plugins gardent leurs propres préfixes. Les comptes incluent les noms historiques et les noms par domaine. Le protocole Python des plugins et Unreal Link sont préservés.

Dans les profils Local contrôlé et Protégé, le chat, le CLI et MCP appliquent **Autoriser l’IA à modifier le document** aux opérations qui modifient un document, un projet ou l’interface. L’import, la sauvegarde, l’écriture dans les bibliothèques et le pilotage générique des menus ou des entrées appliquent aussi **Autoriser l’accès aux fichiers**. Les quatre profils valident les arguments. Pour `shaderixel.document_save`, utilise un chemin absolu et passe `overwrite: true` dans l’appel pour remplacer un fichier existant. L’appel attend la fin de l’écriture et en signale l’échec si nécessaire.

### Trouver et exécuter une fonction

Dans **Plugins > Explorateur API**, recherchez une fonction, ouvrez ses schémas, modifiez les arguments JSON puis choisissez **Vérifier** ou **Exécuter**. Le MCP, le CLI, les actions et les clients C/C++ et Python utilisent le même registre. Les identifiants historiques et les alias courts désignent la même opération.

- Vérifiez le chemin de l’exécutable associé au PID avec `ShaderixelCli.exe instances` et le gestionnaire de processus. Utilisez l’application et le CLI de la même installation. Lancez `ShaderixelCli.exe --instance PID invoke api.status` avant un lot. Le test attend une réponse du thread de l’éditeur pendant cinq secondes. En cas de `NotReady`, vérifiez le PID et réessayez avant de créer un projet. Un simple `list` ne vérifie que le registre.
- `operationCount` donne le nombre d’opérations distinctes et `aliasCount` celui des noms supplémentaires. `total` et `countsByKind` tiennent compte des filtres avant pagination. Avec `kind: "all"`, les contrôles peuvent changer en fonction du document et de l’indexation. Pour découvrir les outils via MCP, utilisez `cy_tools_search`, puis `cy_tools_describe`.
- `api.catalog` énumère par défaut les opérations. Utilisez `kind` avec `menu`, `panel`, `control`, `tool`, `action`, `effect`, `brush`, `material`, `function` ou `all`. `query` filtre le texte. Passez `nextOffset` comme nouvel `offset` jusqu’à sa disparition. Le plafond de `limit` est de 100. Attendez la fin de `indexing` pour les menus et panneaux.
- Chaque ligne fournit `operation` et une première version de `arguments`. Consultez `api.describe` avec `operation` pour les champs requis, les résultats et les droits. `api.check` contrôle les arguments et le profil MCP sans exécuter. L’existence d’un fichier et la compatibilité avec le document sont vérifiées à l’exécution.
- Les outils, les commandes d’action comme `action.rotate`, les pointes, les matériaux et les fonctions de bibliothèque ont des appels directs. Pour un menu, `ui.activate` déclenche la commande. Pour un panneau ou un contrôle, il le révèle. Les réglages accessibles uniquement dans l’interface se manipulent ensuite avec `ui.state` et `ui.input`. Un dialogue système peut demander une intervention locale.
- Les permissions du profil s’appliquent à l’Explorateur et aux clients MCP. Un plugin lancé localement et une macro locale conservent leurs droits de confiance. Les contrôles de schéma restent communs.

Exemple en Code Mode pour découvrir les décalques accessibles dans la version ouverte

```js
const page = await tools.call("api.catalog", {query: "decal.", kind: "operation"});
return {operations: page.items, schema: await tools.call("api.describe", {operation: "decal.add"})};
```

### Piloter un graphe et exporter vers Unreal

`graph.catalog` affiche les définitions de la version ouverte. Choisis la famille `nodes`, `math`, `execution` ou `shader`. Le champ facultatif `id` limite la réponse à une définition. Pour les nœuds, utilise `kind` dans `node.add` quand `creatable` vaut `true`. Les nœuds du document et les opérations internes d’un graphe d’effet ont chacun leur catalogue.

- `graph.info` donne les nœuds et leurs broches. Les indices commencent à zéro. Sur une entrée reliée, `from` désigne le nœud source et `output` sa sortie. `node.link` utilise ces deux champs avec `to` et `input`. Utilise `from: 0` pour débrancher.
- `node.add` accepte les surfaces, effets, fusions, séparateurs RGBA, relais, valeurs, calculs, outils, variables (`varget`, `varset`), événements et actions. Pour une variable, `op` désigne son nom et `value` initialise la variable lors de sa création. Une modification de sa valeur via `node.update` est partagée. Créer une action ne la lance pas.
- `node.update` accepte une valeur typée telle que `{"type":"Float","f":0.5}`. Ajoute `input` pour changer une entrée non reliée. Pour exposer un paramètre d’effet, passe son identifiant dans `paramPin`, puis cherche le champ `param` dans les entrées renvoyées. Pour le masquer, débranche-le et rappelle `node.update` avec `paramPin` et `visible: false`.
- `effect.graph_get` lit le graphe visuel, les paramètres évalués et les palettes reliées. `effect.graph_set` remplace le graphe dans le document. Cible un nœud avec `node`, un calque avec `layer` ou son filtre avec `layer` et `filter` (indice à partir de zéro).

Dans Code Mode, cet exemple lit le nœud d’effet 3 du document NADIR et prépare la mise à jour de son instance Unreal. Adapte les identifiants au résultat de `graph.info`.

```js
const fx = await tools.call("effect.graph_get", {node: 3});
const result = await tools.call("effect.graph_unreal", {
  node: 3, mode: "coating", folder: "/Game/Nadir/Materials",
  parent: "M_SX_Nadir", instance: "MI_SX_Nadir", instanceOnly: true
});
return {wear: fx.params.P_Wear, python: result.python};
```

`effect.graph_unreal` renvoie le script Python sans écrire de fichier ni lancer Unreal. L’export complet fournit aussi `hlsl` et accepte jusqu’à quatre chemins de textures Unreal dans `textures`. Les modes PBR opaques `base` et `coating` demandent un nom d’instance et acceptent une normale `detailNormal`. En mode `coating`, une palette unique est détectée automatiquement. Choisis `paletteNode` parmi les palettes retournées ou passe `0` pour les ignorer. Le mode `translucent` conserve le rendu non éclairé. Avec `instanceOnly: true`, le script PBR applique les valeurs sur un parent existant sans remplacer les textures.

Les plugins Python lancés par Shaderixel utilisent le [client Python externe](../sdk/examples/script_plugin/shaderixel_client.py). `call("effect.graph_get", {"node": 3})` et `call("shaderixel.effect_graph_get", {"node": 3})` sont équivalents. Le client fournit `catalog()`, `describe()` et `check()`. Le SDK C/C++ fournit `operations_json()` et `call()`. Les deux annoncent `id`, `alias`, `writes`, `files` et `mcp`, avec les schémas `inputSchema` et `outputSchema` en Python ou `input` et `output` en C.

### Piloter l’interface

`shaderixel.ui_state` lit les panneaux et les contrôles visibles. `query` recherche aussi dans l’index des menus et des panneaux. Utilise `shaderixel.ui_activate` avec le `label`, le `kind` et le `path` d’un résultat pour lancer une commande de menu, révéler un panneau ou aller à un réglage. Les commandes disponibles dépendent du document et de l’état de l’interface.

`shaderixel.ui_input` accepte `click`, `drag`, `scroll`, `key` et `text`. Les coordonnées sont en pixels dans la fenêtre principale, avec l’origine en haut à gauche. Un clic sur un contrôle peut aussi utiliser `id` et `frame` de la dernière observation. `shaderixel.ui_capture` renvoie une ressource PNG privée de la fenêtre principale. Ces outils agissent sur Shaderixel. Les fenêtres des autres applications, les sélecteurs de fichiers Windows et les panneaux détachés restent hors de ces entrées. Les outils à chemin explicite permettent d’ouvrir et d’enregistrer directement depuis le terminal.

### Paint 3D et particules

- `paint3d_new`, `paint3d_info` et `paint3d_texture_set` créent un projet, décrivent ses matériaux et tuiles UDIM, et règlent les canaux par jeu de textures.
- `paint3d_camera` et `paint3d_environment` règlent la vue 3D. `paint3d_material` et `paint3d_brush` sélectionnent la matière et le pinceau. `paint3d_stroke` peint un trait multicanal annulable depuis la caméra, en utilisant des points normalisés dans la vue.
- `particles_info`, `particles_configure` et `particles_save` exposent les presets, les scripts d’émission, d’évolution et d’impact, leurs réglages conditionnels et les groupes. `particles_play` émet, rejoue, valide ou annule l’aperçu. `particles_gesture` récupère le geste et ses réglages pour le même modèle.
- `paint3d_bake` pilote la cuisson. `paint3d_export_presets` liste les modèles et `paint3d_export` attend l’écriture des cartes PBR en atlas ou par tuile. `document_save` et `document_open` gèrent les projets `.sx3d`.

```powershell
'{"mesh":"sphere","resolution":1024}' | .\ShaderixelCli.exe invoke shaderixel.paint3d_new -
'{"points":[[0.43,0.5],[0.57,0.5]]}' | .\ShaderixelCli.exe invoke shaderixel.paint3d_stroke -
```

### Contrôler le relief avant un export en série

Avec `paint3d.new`, utilisez `mesh: "file"` et `preserveUvs: true` pour un motif répété au-delà de la tuile 0–1. Cela désactive le regroupement automatique en atlas. Les options `autoUv`, `perTile` et `tileResolutions` sont alors incompatibles. Pour plusieurs tuiles UDIM distinctes, gardez le réglage par défaut. Vérifiez `uv.min`, `uv.max` et `uv.addressing` dans `paint3d.info` après import.

`paint3d.preview` rend une image PNG sans l’interface et restitue la caméra, l’exposition, les UV et le POM dans `settings`. Le rendu raster utilise la qualité 0 ou 1 et accepte de 64 à 4096 pixels par dimension. Les réglages de la vue interactive sont restaurés. `parallax: false` désactive le décalage des UV du support et des décalques en gardant les normales. La comparaison dans Unreal reste utile pour contrôler le parent et la compression des textures.

```powershell
# $cli désigne le CLI installé et $sessionId le PID vérifié dans instances.
$vue = @{ width = 1280; height = 720; yaw = 1.04; pitch = 0.32; exposure = 0; quality = 1 }
foreach ($actif in $false, $true) {
    $vue.parallax = $actif
    $capture = $vue | ConvertTo-Json -Compress | & $cli --instance $sessionId invoke paint3d.preview - | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { throw "Échec de la capture" }
    & $cli --instance $sessionId download $capture.reference.uri "$PWD/grille-$actif.png"
}
```

Le CLI et MCP renvoient une référence privée à télécharger dans la même session. Les plugins locaux reçoivent `file` dans leur espace de travail.

### Décalques et relief POM

**Fichier > Publier un décalque MeshShade** aplatit le composite actuel en PNG RGBA. Choisissez un dossier neuf. Les cartes facultatives sont copiées. Le fichier `Decal.decal.json` suit `MeshShade.Decal.1`. Il conserve l’alpha droit et une opacité séparée. Les normales DirectX sont converties en +Y. ORM contient l’occlusion, la rugosité et le métal. La couleur et l’émission sont en sRGB. Une hauteur produit en plus `Decal.sxdecal.json` pour les clients Shaderixel qui prennent en charge le POM.

Dans **Paint 3D > Fichier > Gérer les décalques**, choisissez le mode et une image ou un préréglage, puis cliquez sur la surface. Le projet embarque les cartes. Changez l’ordre, la position, le mode ou la matière après la pose. Le mode de peinture dans la texture reste accessible dans l’onglet Décalque. Les deux modes indépendants utilisent le volume en aperçu. Le mode mesh découpe les triangles du support à l’export et produit un maillage UV autonome. Le mode projeté garde son volume et fournit aussi une géométrie statique quand il touche le support.

Exemple de plugin Python sur une sphère Paint 3D

```python
from shaderixel_client import call, catalog

print([op["alias"] for op in catalog(query="decal.")])
badge = call("decal.add", {
    "path": "D:/Badges/Decal.sxdecal.json", "mode": "projected",
    "center": [0.4, 0, -0.87], "normal": [0.4, 0, -0.92],
    "width": 0.73, "height": 0.73, "depth": 0.49
})
call("decal.update", {"id": badge["id"], "mode": "mesh", "rotation": 25})
call("paint3d.pom", {"enabled": True, "heightMap": "D:/Badges/Support.png",
                     "scale": 0.012, "minSteps": 8, "maxSteps": 48})
print(call("paint3d.export_unreal", {"folder": "D:/Exports/Essai01"}))
```

- `decal.list` donne les identifiants, les réglages et le repère du modèle. La position source avant conversion OBJ vaut `center / srcScale + srcCenter`. Les dimensions sont totales, la rotation est en degrés horaires. `decal.update` accepte aussi `index` à partir de zéro, `enabled`, `path`, `heightMap` et `pom`. `decal.delete` est annulable.
- `decal.publish` publie depuis le composite. `decal.export` exporte la pile visible, les préréglages et les PNG mutualisés, le manifeste `.sxdecals.json`, les OBJ et les glTF. Ces deux opérations attendent un nouveau dossier absolu dans `folder`.
- `paint3d.export_unreal` accepte un dossier absolu absent ou vide. Un fichier ou un dossier occupé provoque `AlreadyExists`, un chemin relatif `InvalidParameters` et un échec d’écriture `WriteFailed`. Pour conserver les exports précédents, passez `onConflict: "newRevision"` et lisez les chemins `folder` et `manifest` retournés. La première révision libre porte le suffixe `_2`, puis `_3` et ainsi de suite.
- Pour habiller un maillage déjà assemblé, passez `materialOnly: true`. Affectez l’instance au bon emplacement de matériau dans Unreal. L’export exclut alors l’OBJ et les décalques. Contrôlez `expectedParent`, `normalConvention`, `uv` et `warnings` dans la réponse, puis le parent effectivement chargé dans le journal Unreal.
- Réglez le POM du support dans **Calques 3D** ou via `paint3d.pom`. Un `heightMap` vide rétablit le canal Hauteur du projet. Les décalques utilisent leur propre carte. Le rouge est linéaire, le blanc représente le sommet et le gris moyen le plan de référence. `scale` donne la profondeur en UV de 0 à 0,25. Les bornes de pas vont de 2 à 64. Commencez vers 0,02 avec des biseaux progressifs. Une hauteur binaire très contrastée accentue les cassures à angle rasant.
- L’aperçu PBR raster accepte 32 décalques, des fichiers de 32 Mo et des images de 4096 × 4096 maximum par carte. Les tuiles filtrées de l’aperçu font 1024, 512 ou 256 pixels selon le nombre de cartes distinctes. Les PNG exportés gardent la résolution d’origine. La vue de rendu par lancer de rayons utilise un autre chemin. Le POM modifie les UV et laisse la silhouette géométrique intacte.
- Le [plugin Unreal](../unreal/ShaderixelLink/README.md) reconstruit les deux types. Le [script MeshShade](../sdk/examples/meshshade_decals.py) convertit un paquet complet en scène MeshShade et peut produire un GLB avec `--exchange`. Placez le dossier `bin/resources` de MeshShade dans `PYTHONPATH` et passez au script le chemin de `meshshade-cli`, le `.sxmat.json` puis le nouveau `.meshshade`. Le projet MeshShade conserve les références aux PNG. Le GLB embarque les marquages statiques. Les clients glTF peuvent lire la hauteur et ses réglages dans `material.extras.shaderixelPom` des glTF individuels.

### Recherche, gros résultats et mesures

La découverte à la demande s’applique au chat et au serveur MCP. `cy_tools_search({view:"categories"})` renvoie les noms des catégories et les nombres de fonctions. `category:"document"` restreint exactement la recherche, et `query` filtre les noms et descriptions complets. Pour la page suivante, recopier les options et ajouter `cursor:nextCursor`. `effect.list` accepte aussi ses propres filtres métier `category`, `query`, `offset` et `limit`.

Le grep natif de CyMCPSDK fonctionne sans exécutable externe. Ajouter `grep:{text,ignore_case,limit,context_lines}` à `cy_tools_call` pour retenir le résultat complet et transmettre seulement les lignes trouvées. Reprendre avec `cy_resources_grep`, le `resource.uri` reçu, `cursor:nextCursor` et les mêmes options. La commande initiale ne s’exécute qu’une fois. Recherche littérale, repli ASCII optionnel, 1 à 100 correspondances et 0 à 5 lignes de contexte ; les curseurs expirent après 60 secondes. Les résultats privés suivent les quotas, le TTL et le propriétaire du contexte d’appel. `ResultFilterFailed` signifie que la commande s’est déjà terminée : ne pas rejouer une écriture.

```powershell
'{"view":"categories"}' | .\ShaderixelCli.exe invoke cy_tools_search -
'{"category":"document","query":"info"}' | .\ShaderixelCli.exe invoke cy_tools_search -
'{"name":"document.info"}' | .\ShaderixelCli.exe invoke cy_tools_describe -
'{"name":"effect.list","arguments":{"limit":3},"grep":{"text":"name","limit":1,"context_lines":1}}' | .\ShaderixelCli.exe invoke cy_tools_call -
```

`shaderixel.render` renvoie `reference.uri` vers un PNG privé. `ShaderixelCli.exe download URI sortie.png` récupère tous les morceaux et écrit le fichier choisi. Les clients MCP peuvent lire `resources/read` et suivre `firstUri` puis `nextUri`. Le stockage temporaire conserve les résultats jusqu’à 15 minutes dans la limite de ses quotas. Il utilise jusqu’à 64 Mio en mémoire et, si activé, 512 Mio sur disque, avec bascule à partir de 1 Mio. Un URI expiré ne rejoue aucune opération.

Le cache de découverte a un TTL de 30 secondes. Le journal de changements du SDK relie les ajouts et retraits d’outils aux notifications sur les clients prenant en charge `subscriptions/listen`. Les clients sans abonnement peuvent redemander la liste. Les lectures du document et les résultats de mutation restent traités au moment de l’appel. Les mesures facultatives `performance-PID.jsonl` contiennent le nom de l’opération, la durée, les volumes et le statut. Elles excluent le texte des messages, les arguments, les résultats et les jetons. Les options de stockage, de cache, de notifications et de mesures prennent effet au prochain lancement de Shaderixel.

## Code Mode et documentation optionnels

Dans `shaderixel_settings.json`, la section `ai` accepte :

| Réglage | Défaut | Effet au prochain lancement |
| --- | --- | --- |
| `compactTools` | `true` | Découverte à la demande pour le chat et MCP |
| `codeMode` | `true` si compilé | Sélectionne `CodeModeGateway`, exige une compilation avec le module |
| `documentationIndex` | `true` | Active `view:"documentation"` et les ressources documentaires |
| `documentationEntries` | `[]` | Index livré par défaut ; un tableau non vide remplace ses liens |

Le Code Mode est compilé et activé par défaut. `-DCYMCP_BUILD_CODE_MODE=OFF`
conserve le gateway standard et son défaut `codeMode:false`. Les choix explicites
enregistrés dans les réglages restent respectés.

Le Code Mode embarqué se compile avec `-DCYMCP_BUILD_CODE_MODE=ON`. CMake lie
`CyMCP::CodeMode` et intègre QuickJS-NG statiquement. Pour compiler hors ligne,
fournir `-DCYMCP_QUICKJS_SOURCE_DIR=CHEMIN` vers QuickJS-NG 0.18.0, commit
`d7215b0ad3fc2c562e8317fd9bca058fd4863804`. La licence est copiée dans
`cymcp-licenses/QuickJS-NG-MIT.txt`. Aucun runtime JavaScript, Node.js, shell ou
processus auxiliaire n’est nécessaire à l’exécution des scripts.

`cy_tools_execute` reçoit `{code,input?}` ; le script est le corps d’une fonction
async. Les API se chaînent dans la VM et seuls le retour et le nombre d’appels
terminés sont transmis. Les valeurs intermédiaires restent dans l’application.
Les limites SDK par défaut s’appliquent : 64 Mio de mémoire, 256 Kio de pile,
5 secondes de temps actif et 64 appels en attente. L’attente des API ne consomme
pas le budget JavaScript. Les handlers du projet restent séquentiels et routés
sur le thread principal. L’annulation est coopérative et ne rejoue aucune action.

```js
const d = await tools.call('document.info', {});
const e = await tools.call('effect.list', {limit: 3});
return {width: d.width, height: d.height, effects: e.effects};
```

Sans ce module, le gateway à cinq outils reste utilisable. Activer `codeMode`
dans un binaire qui ne le contient pas produit une erreur `Unsupported` explicite.
Codex app-server utilise les outils dynamiques ; les API utilisent leurs appels
de fonctions. Claude Code utilise son MCP natif et ACP reçoit des serveurs HTTP
dans son format natif. Les autres CLI, dont `codex-exec`, nécessitent leur propre
configuration MCP avec l’URL copiée du panneau : leurs adaptateurs ne prennent
pas les outils hôtes. Aucun changement de fournisseur automatique n’est effectué.

L’index est un ensemble de métadonnées : rien n’est téléchargé ni lu au démarrage.
L’index livré contient le guide IA Markdown, le lien du lecteur CyDoc complet et
les versions Markdown anglaise/française du manuel. `readable:true` indique une
ressource enregistrée et autorisée, à lire avec `cy_resources_read`. Le lien
CyDoc conserve sa route et demande un lecteur côté client. Les ressources livrées
sont `shaderixel://assistant/guide`, `shaderixel://documentation/manual-en`,
`shaderixel://documentation/manual-fr` et `shaderixel://documentation/integration`.
Les fichiers sont ouverts seulement à la demande ; un fichier modifié est refusé
avec `ResourceChanged` jusqu’au redémarrage pour conserver une lecture cohérente.

Les entrées personnalisées exigent `id`, `title`, `uri` et acceptent `kind`
(`ai` ou `app`), `format`, `mime_type`, `description`, `language`, `version`.
CyDoc, Markdown, HTML, PDF, OpenAPI et les formats personnalisés sont conservés.
Un lien personnalisé ne donne aucun accès implicite au disque ou au réseau.
Exemple à fusionner avec les réglages existants : [mcp-settings.json](../examples/mcp-settings.json).

## Traces CyInsight

`-DCYMCP_ENABLE_INSIGHT=ON` instrumente le SDK et les points d’entrée de Shaderixel.
Le SDK vérifie une dépendance partagée CyInsightLib 0.1.1 ; sans package fourni,
il utilise la révision figée `bc844721f2c1be0d037cc506be4f7d0d921329a4`.
`-DFETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB=CHEMIN -DCYMCP_INSIGHT_FETCH=OFF` choisit
des sources locales, ou fournir le package partagé via `CMAKE_PREFIX_PATH`.
Le mode OFF n’ajoute aucune dépendance CyInsight.

`SHADERIXEL_TRACE_FILE` sélectionne un fichier UTF-8 dont le dossier existe.
Sans cette variable, aucune capture ne démarre. Une session unique appartient
à l’application, avant ses objets et workers ; elle se termine après leur arrêt.
Les portées ont des noms statiques et ne contiennent ni arguments, ni scripts,
ni liens, ni résultats. La DLL commune est copiée à côté des exécutables Windows
et les outils de packaging la distribuent avec sa licence. Sur Linux, la copie
des dépendances partagées conserve le même runtime commun.

## Build et vérification locale

`build.bat Release` compile à partir du dépôt frère `CyMCPSDK`. Pour choisir un autre dossier, configure CMake avec `-DSX_CYMCP_SOURCE_DIR=CHEMIN`. Cette intégration utilise CyMCPSDK `0.8.0`, révision `721df76c33e49d7d7b05bb55dc388e2b2207184b`, qui comprend la correction des timeouts HTTP sous charge parallèle après le tag 0.8.0. CMake récupère cette révision sur GitHub si les sources locales sont absentes. `ShaderixelCli.exe version` indique la révision réellement compilée.

Le transport HTTP nécessite une installation de développement libcurl avec TLS. CMake reconnaît l’installation Windows locale du SDK (`.tools/curl/windows-x64`) si elle existe. Sinon, fournis `-DCURL_ROOT=CHEMIN` ou `-DCMAKE_PREFIX_PATH=CHEMIN`. La compilation locale utilise libcurl statique avec Schannel ; pour une autre distribution, fournir les DLL et notices des dépendances TLS choisies. La licence curl est copiée dans `cymcp-licenses` et dans le paquet Shaderixel.

```powershell
# Depuis un terminal développeur Visual Studio, activer le probe SDK :
cmake -S . -B build/Release -G Ninja -DCMAKE_BUILD_TYPE=Release -DSX_BUILD_MCP_TESTS=ON
cmake --build build/Release --target Shaderixel ShaderixelVk ShaderixelCli ShaderixelMcpProbe
cmake --build build/Release --target ShaderixelMcpGatewayTests
ctest --test-dir build/Release -R shaderixel_mcp_gateway --output-on-failure -j 4
python tools/mcp/test_shaderixel_mcp.py build/Release
python tools/mcp/test_shaderixel_mcp.py build/Release --backend vulkan
# Après compilation avec CYMCP_BUILD_CODE_MODE=ON, vérifier aussi les scripts :
python tools/mcp/test_shaderixel_mcp.py build/Release --code-mode
# Optionnel : vérifier aussi la découverte réelle des ports dans CyMCPHub.
python tools/mcp/test_shaderixel_mcp.py build/Release --hub ../CyMCPHub/build/Release/CyMCPHubMcp.exe
python tools/mcp/test_shaderixel_controls.py build/Release
python tools/mcp/test_shaderixel_controls.py build/Release --backend vulkan
python tools/mcp/test_graph_access.py build/Release
python tools/mcp/test_api_decals.py build/Release
python tools/mcp/test_api_decals.py build/Release --backend vulkan
# Exemple procédural avec NumPy dans un nouveau dossier
python tools/mcp/demo_pom.py build/Release build/DecalStudio
```

Le test local lance des copies isolées de Shaderixel et un fournisseur HTTP simulé. Il vérifie l’annonce publique, `probe_local_mcp`, les quatre profils enregistrés et les anciens réglages sans profil, les permissions de `/mcp` et `/v1`, les opérations métier, le rendu par morceaux, le chat progressif, l’annulation et la restauration. Pour agir avec un outil d’une autre application, utilise le client MCP de cette application ou un client externe configuré. Le chat intégré ne charge pas de catalogues distants dans cette intégration.


## Cibles portables

L’éditeur reste ciblé Windows et Linux. La nouvelle couche `ToolSurface` et
ses tests utilisent uniquement Core et le module Code Mode optionnel ; ils
se compilent aussi pour Android sans porter l’interface, le GPU ou les transports.

Sous Linux, `bash tools/mcp/test_portable.sh CHEMIN_SDK [CHEMIN_QUICKJS]` compile les
deux modes et lance quatre processus de test simultanés par mode. Le projet
CMake autonome est `tests/mcp`. Il peut aussi être compilé sous Windows avec
Visual Studio, avec ou sans `CYMCP_ENABLE_INSIGHT`.

Pour Android, configurer `tests/mcp` avec le toolchain CMake du NDK 26+,
`ANDROID_ABI=arm64-v8a`, `ANDROID_PLATFORM=android-26`, `ANDROID_STL=c++_static`,
`SX_CYMCP_SOURCE_DIR` et, pour le mode activé, `CYMCP_BUILD_CODE_MODE=ON`.
Compiler `ShaderixelMcpGatewayTests`, transférer ce seul exécutable avec adb dans
un dossier de test et l’exécuter avec `TMPDIR=/data/local/tmp`. Aucun interpréteur
séparé n’est nécessaire. Les tests couvrent découverte, catégories, documentation,
grep avec contexte et pagination sans rejeu, propriétaires, politiques et annulation.
Le mode activé ajoute chaînes d’API, grep avant transfert dans la VM et VM concurrentes.
