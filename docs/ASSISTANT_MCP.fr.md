# Assistant, CLI et MCP dans Shaderixel

Le panneau **Assistant IA**, `ShaderixelCli.exe` et le serveur MCP utilisent les mêmes opérations. Les appels portant sur le document, ses calques ou le rendu s’exécutent sur le thread principal de l’instance ouverte.

## Préparer un matériau Paint 3D

Commencez par `api.status` sur le PID choisi. `ready` indique que le thread de l’éditeur répond, y compris fenêtre réduite. Attendez la fin d’un chargement, d’une cuisson ou d’une sauvegarde si `busy` vaut vrai. Lisez `phase`, `progress` quand il est disponible et `retryAfterMs`. Une phase `dialog` demande de consulter la fenêtre. Un délai dépassé ne confirme jamais l’annulation d’une écriture. Vérifiez le résultat avant de la rejouer.

Les panneaux **Calques 3D → Cartes PBR et masques** et **Glace opaque** appellent le même registre que le CLI. L’Explorateur API permet de modifier les arguments JSON. Pour le traitement isolé sous Windows, consultez le [guide des lots](../sdk/examples/Paint3DBatch.md). Le script vérifie les reçus de l’installation et la capacité du CLI avant d’ouvrir son processus dédié.

### Cartes PBR et corrections

1. Créez un projet avec `paint3d.new` et les UV d’origine. Pour cet import, utilisez un seul slot sans UDIM et une résolution de projet jusqu’à 8192 px par côté. Le projet peut être rectangulaire (`aspect`). Les PNG 8 ou 16 bits, JPG, TGA et BMP d’une autre taille sont ramenés à cette résolution, ce que la réponse signale dans `notes`. Les canaux correspondants doivent être actifs.
2. Lisez `paint3d.info` pour identifier les cartes `embedded`. `paint3d.import_maps` importe la couleur en sRGB et les données en linéaire. Les chemins absolus explicites priment sur les images embarquées. Les normales glTF sont OpenGL. Un fichier externe impose `normalConvention` parmi `DirectX` et `OpenGL`. La conversion vers DirectX inverse le vert une seule fois. La carte `height` est réservée au POM sans l’activer. Un fichier illisible annule la demande entière, sans écraser un import validé. Pour donner une nouvelle version d’une carte déjà liée, ajoutez `replace=true` : les calques restent et les corrections sont recalculées. Toute opération sur un document accepte `document`, l’identifiant `id` donné par `document.list`, pour travailler dans un onglet qui n’est pas affiché.
3. Le calque de sources est verrouillé. Peignez au-dessus. Consultez les corrections dans `paint3d.info.masks`. Leur ordre est significatif. Chaque étape applique `saturate(rugosité + delta × masque)` en repartant de la source initiale. Un masque neutre ne change pas les données. Les réglages `low`, `high`, `invert`, `opacity` et `blur` modulent son poids. `paint3d.mask` accepte `add`, `update`, `move` avec un index à partir de zéro, et `delete`.
4. Enregistrez avec `document.save` dans un nouveau fichier `.sx3d`. Les PNG utilisés pour les corrections sont embarqués. La matière exportée par `paint3d.export_unreal` contient les corrections déjà appliquées dans l’ORM. Le manifeste les liste dans `bakedCorrections`. Pour une autre topologie, commencez par `paint3d.reproject`.

Exemple avec une fonction `call(nom, arguments)` reliée au CLI ou au MCP du processus sélectionné.

```python
call("paint3d.new", {"mesh":"file","path":"D:/Pilot/AL03.glb","preserveUvs":True,"resolution":4096})
call("paint3d.import_maps", {"embedded":True,"slot":"Surface","masks":"D:/Pilot/Masques.png"})
cuivre = call("paint3d.mask", {"action":"add","name":"Cuivre","channel":"r"})["masks"][-1]["id"]
call("paint3d.mask", {"action":"update","id":cuivre,"delta":0.15})
img = call("paint3d.mask_preview", {"id":cuivre})
call("paint3d.export_unreal", {"folder":"D:/Pilot/UE","materialOnly":True,"onConflict":"newRevision"})
```

### Reprojection et couverture UV

Ouvrez la **cible** avec ses nouvelles UV. `paint3d.analyze` demande un dossier absolu neuf et accepte une résolution `size`. `paint3d.reproject` prend le modèle source texturé en `sourceMesh` et crée les cartes à la résolution de la cible. Les deux commandes laissent le projet intact.

```python
qa = call("paint3d.analyze", {"folder":"D:/Pilot/Controle"})
result = call("paint3d.reproject", {
    "sourceMesh":"D:/Pilot/Original.glb", "folder":"D:/Pilot/Transfert",
    "embedded":True, "front":0.04, "back":0.02, "padding":8, "minDot":0.25
})
if result["covered"] and not result["missed"] and not result["overlaps"]:
    call("paint3d.import_maps", result["maps"])
```

- Avec `alignment=file` les géométries partagent l’origine et les unités du fichier cible. Pour une source décalée, essayez `sourceYaw` en degrés autour de Y puis `alignment=center`. Le mode explicite `fitBounds` ajuste séparément les trois dimensions de la copie source au volume cible et transforme les normales en conséquence. `shiftX`, `shiftY` et `shiftZ` ajoutent une translation dans l’espace normalisé cible. Vérifiez le rapport `alignment`, la liste `missing` et les erreurs avant d’accepter le résultat. Les distances avant et arrière sont exprimées dans son espace normalisé. La cage automatique suit les normales de la cible. Un fichier `cage` doit avoir les mêmes triangles dans le même ordre. Sa position interpolée fixe la direction et la limite avant pour chaque texel. `matchByName` rapproche les noms de pièces sans tenir compte de la casse et des suffixes `_low` et `_high`.
- La reprojection travaille sur un seul atlas carré et un seul jeu de textures par modèle. Les PNG explicites priment sur les cartes GLB embarquées. Utilisez `embedded=false` pour transférer seulement les cartes indiquées. Pour un fichier de normales, indiquez sa convention. Le traitement passe de la base tangente de la source à celle de la cible. La sortie est en DirectX.
- `paint3d.check_source` lit un modèle sans l’ouvrir. Chaque matériau donne ses bornes UV, `crossingTriangles`, ses cartes (`embedded`, `repeated` pour une répétition `KHR_texture_transform`, `factor` pour une valeur sans texture) et ses facteurs. `recommended` vaut `import_maps`, `reproject` ou `none`, et `issues` explique pourquoi. Appelez-le avant de créer un atlas ou un lot.
- Pour un GLB à plusieurs matériaux ou à UV répétés, ouvrez-le avec `autoUv=true`, puis donnez le même fichier en `sourceMesh`. Les motifs gardent leur échelle. La teinte, la rugosité, le métal et l’intensité de normale de chaque matériau sont appliqués, et un matériau sans texture reçoit ses valeurs. `method` vaut `sameGeometry` quand les triangles se correspondent un à un, sans lancer de rayon. `reducedDetail` donne la part des texels où l’atlas est au moins deux fois moins fin que la texture d’origine. `sets` liste sous `notTransferred` l’émission et l’occlusion séparée, qui restent à fournir. Les rotations `KHR_texture_transform` ne sont pas reprises.
- `report.json` contient les réglages, `covered`, `missed`, `missRate`, `overlaps`, `outsideTriangles` et `degenerateTriangles`. Le taux d’échec est calculé sur les texels couverts. La carte `diagnostic.png` code les échecs en rouge, les correspondances en vert et les chevauchements dans le canal bleu. Les marges de dilatation restent hors des statistiques. Deux faces superposées ne peuvent pas recevoir deux valeurs distinctes dans un seul atlas.

### Projections et finitions

`paint3d.project_reference` prend une `image` PNG et un `mask` facultatif de même résolution. La visibilité est calculée par rayon dans une caméra perspective. Les paramètres `yaw`, `pitch` et `fov` sont en radians. La première surface visible reçoit les couleurs pondérées par l’alpha et le canal rouge du masque. Le résultat est un calque modifiable. Rejouez l’étape de recette pour changer la caméra.

Pour une vraie photo, donnez plutôt `views`, le fichier de photos calées de MeshShade (`meshshade.photo_views.v1`), et `view`, le nom de la photo. La caméra exacte de la photo remplace `yaw`, `pitch`, `distance`, `fov` et `target`. Avec `views` seul, toutes les photos du fichier sont accordées en couleur et mélangées dans un seul calque. `photos` choisit lesquelles, avec `weight`, `mask`, `keep` et `minFacing` pour chacune. `unitToCm` vaut 100 pour un modèle en mètres et 1 pour un modèle en centimètres, `meshUp` vaut `z` si le modèle a Z vers le haut.

`paint3d.projection` crée un matériau triplanaire depuis `baseColor`. Passez ensuite son identifiant `material` pour le modifier. Les cartes optionnelles sont `normal` DirectX, `height`, `ao`, `roughness` et `metallic`. Elles restent liées à leurs fichiers. Utilisez `scale` pour la fréquence en espace normalisé ou `periodCm` et `unitToCm` pour les dimensions physiques. `space=world` conserve l’origine du fichier. Une transformation d’instance externe se décrit avec `rotateX/Y/Z` en degrés et `xCm/yCm/zCm` en centimètres. Les masques UV restent liés au modèle.

### Matériaux intelligents et procéduraux

Les opérations suivantes partagent les mêmes paramètres dans le MCP, les SDK et l’explorateur API. Dans Calques 3D, ouvrez **+ Matériau** puis **Surface procédurale PBR**. Le graphe d’exemple, les couleurs et les valeurs physiques se règlent directement dans le panneau. Le graphe complet reste modifiable par appel et dans le fichier `.sx3d`.

1. Appelez `paint3d.smart_material` avec `action=list` pour voir la bibliothèque, les pièces, les slots et le nombre de composantes de couleur. `action=apply` ajoute la pile `name` en une seule opération annulable. `action=save` exige un nouveau nom et enregistre remplissages, graphes de surface et masques générés. Les coups de pinceau, les pixels projetés et les corrections manuelles restent dans le projet.
2. Pour `abrasion`, renseignez `widthCm` et `unitToCm`. La distance à l’arête convexe détermine le masque avant réglage de la couverture et du contraste. La bande est limitée au quart d’une unité du maillage normalisé. Pour `rust`, `corrosion` et `curvature`, lancez `paint3d.bake` avec `kind=smart_masks`, puis attendez la fin de la cuisson. Pour `vertex`, `part` ou `slot`, indiquez `index` à partir de zéro. Une valeur de sommet est interpolée entre les trois sommets. Le réglage initial du masque vertex conserve la valeur du canal. Pour `deposit` et `rain`, `direction` désigne la provenance des dépôts. Cinq rayons testent les obstacles. Les UV superposées partagent leurs masques. Utilisez des îlots séparés pour distinguer les pièces.
3. Pour une matière procédurale, partez d’une recette ou composez vos nœuds comme décrit ci-dessous.

### Matières procédurales à l’échelle réelle

Une matière procédurale se calcule de deux façons, avec le même graphe et le même résultat :

- `surface.generate` écrit les cartes dans un dossier en un seul appel, sans ouvrir de projet ;
- `paint3d.procedural` crée un calque modifiable dans le projet Paint 3D actif.

Commencez par `surface.recipes`, qui donne les matières prêtes à l’emploi avec leur taille et leur profondeur. `facade_brick`, `facade_ashlar`, `facade_rubble`, `facade_peeling_render`, `facade_painted_wood`, `roof_slate` et `ground_setts` sont construites en centimètres et en millimètres. Les recettes plus anciennes portent `scale: "relative"`.

```json
{
  "recipe": "facade_brick",
  "folder": "D:/Sortie/Mur",
  "name": "Mur",
  "size": {"widthCm": 200, "heightCm": 200},
  "width": 2048,
  "set": {"bricks": {"jointMm": 12, "edgeMm": 2.5}},
  "masks": [{"name": "Joints", "node": "bricks", "component": "g", "invert": true}]
}
```

L’appel écrit `BaseColor`, `Normal` (DirectX), `ORM`, `Height` en gris 16 bits, les masques demandés et `Mur.surface.json`. Ce dernier fichier contient toute la recette : passez son chemin dans `recipe` pour refaire exactement les mêmes cartes. `stats` donne le minimum, le maximum et la moyenne de chaque canal, et `pomScale` la profondeur à donner au parallax. Un fichier existant est gardé, sauf avec `overwrite`.

#### Composer ses nœuds

`surface.nodes` décrit chaque nœud : entrées, paramètres avec leurs bornes, contenu de chaque composante. Un motif sépare le relief, la couleur et les masques, ce qui permet de régler l’un sans changer l’autre.

| Nœud | Rôle |
|---|---|
| `sx_masonry`, `sx_shingles`, `sx_planks`, `sx_cells` | Briques et pierres, ardoises et tuiles, planches, moellons et pavés |
| `sx_noise`, `sx_streaks` | Nuages, grain et fissures, coulures verticales |
| `sx_levels`, `sx_threshold`, `sx_equalize`, `sx_math`, `sx_mask_mix` | Niveaux, couverture exacte d’un masque, répartition uniforme, calcul, mélange par masque |
| `sx_colorize`, `sx_channel` | Couleur depuis un masque et une variation, extraction d’une composante |
| `sx_height_ao`, `sx_relief_masks` | Occlusion, arêtes et creux déduits du relief en millimètres |

```json
{
  "size": 200,
  "depthMm": 12,
  "nodes": [
    {"id": "briques", "effect": "sx_masonry", "params": {"lengthCm": 22, "heightCm": 6.5, "jointMm": 10}},
    {"id": "nuages", "effect": "sx_noise", "params": {"sizeCm": 40}},
    {"id": "egal", "effect": "sx_equalize", "inputs": ["nuages"]}
  ],
  "height": "briques",
  "outputs": {
    "baseColor": "#8a4a35",
    "roughness": {"node": "egal", "component": "r", "low": 0.75, "high": 0.92},
    "metallic": 0
  }
}
```

- `size` est la taille réelle de la texture en centimètres, un nombre ou `{widthCm, heightCm}`. `depthMm` est la profondeur entre le noir et le blanc de la hauteur. La normale et l’occlusion en sont déduites avec la pente exacte, quelle que soit la résolution. N’ajoutez alors ni `intensity` ni `heightRange`.
- `outputs` relie chaque canal à une valeur, à une couleur ou à la composante d’un nœud (`r`, `g`, `b`, `a`, `luma` ou `color`). `low` et `high` sont les valeurs du canal quand le nœud vaut 0 et 1, `invert` les échange. Une rugosité constante ou issue d’un autre nœud ne dépend plus de la hauteur.
- Un canal sans sortie suit les réglages `pbr`.
- `code` remplace `effect` pour une fonction Slang ou HLSL de signature `float4 Effect(EffectContext c)`. `c.uv` donne la position de 0 à 1. Sans annotation, les entrées sont celles de `inputs`.
- Chaque `id` est unique et une entrée vise un nœud précédent. Le graphe accepte 48 nœuds et des côtés de 8192 px, avec au plus 24 nœuds à cette taille. Un graphe trop lourd est refusé avant le calcul.

Dans un projet, le résultat donne `material` et `graph`. Renvoyez uniquement `material` pour relire la matière. Ajoutez `set`, `outputs` ou `nodes` pour la modifier. `paint3d.relief` lit ou règle la taille et la profondeur du projet entier. Dans l’interface, ouvrez **+ Matériau** puis **Surface procédurale PBR** dans Calques 3D. Taille, profondeur, sorties et paramètres de chaque nœud s’y règlent directement.

`paint3d.export_map` mesure ou écrit une seule carte en gris linéaire 16 bits : un canal (`channel`) ou un nœud (`material` et `node`). Sans `file`, il renvoie seulement les mesures, dont les quantiles. Servez-vous-en pour régler la rugosité moyenne d’une famille de matières.

`sx_distance` calcule un champ signé approximatif, centré sur 0,5. `sx_flood` propage les étiquettes par voisinage à quatre connexions en 16 passes. Vérifiez les îlots longs et sinueux. `sx_warp` et `sx_slope_blur` prennent la source puis la carte de déformation.

### Travailler sans ouvrir l’éditeur

Sous Windows, un script peut appeler toutes les opérations sans fenêtre et sans toucher à l’éditeur ouvert. Un Shaderixel privé et caché démarre avec un profil temporaire, puis se ferme.

```powershell
.\ShaderixelCli.exe --headless invoke surface.generate '@mur.json'
.\ShaderixelCli.exe --headless run '@etapes.json'
```

`run` enchaîne plusieurs opérations dans la même session. `$mur.recipeFile` reprend un résultat de l’étape `mur`, et `$$` écrit un vrai signe dollar.

```json
{"steps": [
  {"id": "projet", "op": "paint3d.new", "args": {"mesh": "file", "path": "D:/Modeles/Tour.fbx", "uvSet": 1, "resolution": 2048}},
  {"id": "brique", "op": "paint3d.procedural", "args": {"recipe": "facade_brick"}},
  {"id": "livraison", "op": "paint3d.export_unreal", "args": {"folder": "D:/Sortie/Tour", "name": "Tour"}}
]}
```

`--headless list all` donne toutes les opérations, `--headless describe surface.generate` leurs paramètres. En Python, le module officiel est `SDK/python/shaderixel.py`. Il n’a aucune dépendance :

```python
from shaderixel import Shaderixel

with Shaderixel() as sx:
    mur = sx.surface.generate(recipe="facade_brick", folder="D:/Sortie/Mur", width=2048)
    print(mur["stats"]["roughness"]["mean"])
```

Une carte graphique reste nécessaire. Sous Linux, `--headless` ne propose que les opérations de personnages.

### Couleurs de sommets, UV et hauteur du modèle

- `paint3d.check_source` lit un modèle sans l’ouvrir. Donnez `expected`, une liste de cartes ou un objet `{matériau: [cartes]}` : `missing` nomme ce qui manque et `complete` vaut faux. `uvSets` donne les noms des jeux d’UV.
- `paint3d.new` accepte `uvSet`, le numéro du jeu d’UV à peindre à partir de zéro. Le même choix figure dans la fenêtre de création, sous **Canal UV**.
- `paint3d.vertex_colors` écrit des masques dans les sommets, avec un rôle par composante. Exemple : `{"r": {"source": "convexity", "role": "usure des arêtes"}, "g": {"source": "concavity", "role": "saleté"}}`. Les sources `ao`, `convexity`, `concavity` et `thickness` demandent `paint3d.bake` avec `kind=smart_masks`. `channel:user0` reprend un canal peint. Le masque est aussi fin que le modèle est dense.
- `paint3d.export_gltf` écrit `COLOR_0` et les rôles dans `extras.vertexColors`. L’export Unreal inscrit les rôles dans la description. Son fichier OBJ ne porte pas les couleurs : prenez-les dans le glTF.
- `paint3d.export_unreal` livre toujours la hauteur en gris 16 bits quand le projet a ce canal. Si le POM est désactivé, le rapport le signale.
- `document.save` avec `compact: true` n’enregistre pas les pixels que les matières procédurales savent recalculer. Le fichier garde les recettes et les redonne à l’ouverture.

### Générer une matière sur le mesh actif

Dans Calques 3D, ouvrez **Cartes PBR et masques → Génération de matière**. L’opération commune est `paint3d.generate`. Commencez par un essai sans écriture.

```json
{"materials":["painted_steel"],"environment":"marine","wear":0.22,"seed":427,"unitToCm":1,"dryRun":true}
```

Vérifiez `assignments`, `texelsPerCm`, `estimatedBCMiB` et `estimatedSurfaceMiB`, puis renvoyez la demande avec `dryRun=false`. Les estimations supposent quatre textures compressées avec mipmaps et des surfaces de travail RGBA16F. Elles excluent la mémoire du moteur et de l’historique. Le plan inclut la recette jusqu’à huit slots. La génération prend en charge les projets carrés jusqu’à 4096 px, 16 slots et 67 108 864 texels cumulés sur les slots.

`paint3d.smart_material` avec `action=list` donne les identifiants. Demandez `action=describe` et `name` pour lire une pile complète. Donnez une matière commune, ou une par slot dans l’ordre du mesh. Sans liste, le générateur cherche l’identifiant dans le nom du slot puis choisit la première recette du style. Les styles sont `industrial_sci_fi`, `industrial`, `sci_fi`, `space`, `alien`, `nature` et `architecture`. `wear` prime sur `age`, converti sur vingt ans et plafonné à 1. Choisissez `dry`, `marine`, `interior`, `outdoor` ou `vacuum`. Sur une matière commune, la nacre, les matières organiques, la glace et le verre initialisent aussi la finition du projet. Les finitions globales restent modifiables par `paint3d.finish`.

Cuisez `smart_masks` avant la génération ou attendez la fin de la cuisson avant le rendu. Les masques `runoff` et `moisture` suivent les pentes et l’exposition de la géométrie. Les masques `polish` et `flake` exploitent la courbure. Les UV partagés conservent les mêmes détails. `sx_surface` offre 16 structures. `sx_detile` varie les répétitions. `sx_height_mix` combine deux hauteurs et `pbr.heightRange` dose la hauteur autour de 0,5 indépendamment de la normale.

Pour transférer plusieurs matériaux ou tuiles, donnez à `paint3d.reproject` un `sourceFolder` absolu contenant par exemple `slot-0.1001.baseColor.png`, `slot-0.1001.orm.png` et leurs équivalents pour chaque couple slot et UDIM. Les indices commencent à zéro. Utilisez les mêmes rôles pour toutes les tuiles et précisez `normalConvention` pour les normales PNG. Quand un slot possède des cartes numérotées au-delà de 1001, ses triangles doivent tenir dans une seule tuile. Avec la seule tuile 1001, ou avec les textures du GLB, les faces qui sortent de 0–1 répètent la texture. `addressing=udim` refuse ces faces et `addressing=repeat` répète toujours. Contrôlez `missRate` et `overlaps`, puis transmettez l’objet `maps` complet à `paint3d.import_maps`.

Sur les cartes importées, `paint3d.mask` accepte `delta` pour la rugosité, `baseColorDelta` et `emissiveDelta` pour les écarts RVB sRGB, `normalStrength` pour la normale, et `metallicDelta`, `aoDelta`, `heightDelta`, `coatDelta`, `transmissionDelta`, `scatterDelta` pour les autres réglages. Le projet conserve les sources. Le parent opaque Unreal laisse les corrections optiques locales dans le PNG Optics, décrit dans le manifeste pour un parent personnalisé.

### Atelier de surfaces

Ouvrez **Calques 3D → Cartes PBR et masques → Atelier de surfaces**. Utilisez un atlas carré de 4 096 px maximum. Les calques sont éditables. Une nouvelle application ajoute une pile. Pour comparer deux âges sans cumuler les couches, annulez la première pile ou repartez du projet source. Les UV superposés partagent leurs pixels, même si les pièces ont des fonctions différentes.

#### Identifier les pièces

**Pièces et vision locale → Identifier les pièces** propose des rôles d’après les noms français ou anglais, les proportions et les composants connectés. Si une porte et sa poignée appartiennent au même composant, essayez **Séparer par plans** puis vérifiez les régions. Plusieurs faces peuvent représenter une seule pièce. Les scores sont indicatifs. Relisez notamment les propositions déduites de la forme seule. Les objets préfixés `UCX_`, `UBX_`, `USP_` ou `UCP_` sont signalés comme volumes de collision. Les vues de reconnaissance les masquent et le rendu du projet conserve la géométrie importée.

Pour activer l’analyse visuelle, lancez [Ollama](https://ollama.com/) sur la même machine. Choisissez une [variante de Qwen3-VL](https://ollama.com/library/qwen3-vl), puis **Vérifier Ollama → Télécharger Qwen3-VL**. Seule cette demande explicite déclenche le téléchargement. Ollama conserve les poids en dehors de Shaderixel. Aucun poids n’est fourni dans l’installateur. **Analyser quatre vues** envoie des PNG numérotés au service local. Avec **Reprendre les suggestions**, vérifiez et corrigez les rôles avant de simuler ou d’appliquer la pile. L’analyse native reste disponible sans modèle.

**Reconnaissance hybride** est décochée par défaut. Activez-la, choisissez un contexte puis cliquez sur **Analyser les pièces et les détails**. Shaderixel mesure les formes, repère les répétitions compatibles et associe une vue de l’assemblage à un rendu rapproché de chaque représentant. **Détail des décisions** permet de comparer le rôle proposé par Qwen avec celui retenu après vérification. Vérifiez les ambiguïtés avant de reprendre les suggestions. Les matériaux génériques et les noms communs à tout un assemblage peuvent induire des erreurs.

Pour le MCP ou le SDK, vérifiez `paint3dHybrid=1` puis appelez `paint3d.vision` avec `{"action":"classify","variant":"8b","hybrid":true,"context":"auto","limit":12}`. Le contexte peut être imposé avec `industrial`, `organic` ou `mixed`. Après `poll`, inspectez `groups`. Chaque groupe distingue le rôle de Qwen assisté par les indices (`visualRole`), la décision (`role`), le motif (`reason`), les copies estimées sur le mesh (`copies`) et les identifiants visibles concernés (`members`). Les scores sont indicatifs. Seules les propositions de cette page entrent dans `assignments`. Les corrections manuelles enregistrées sont exclues de l’analyse hybride. Les cas à revoir restent dans `uncertain`. En cas de réponse tronquée, réduisez `limit` et avancez avec `offset`.

| Appel MCP ou CLI | Utilisation |
| --- | --- |
| `paint3d.semantics` | `planes` sélectionne le découpage. `offset` commence à 0, `limit` vaut 1 à 128, les identifiants de région commencent à 1. Conservez `fingerprint` et `planes`. |
| `paint3d.vision` | `action` vaut `check`, `pull`, `classify`, `poll` ou `cancel`. Les variantes sont `2b`, `4b`, `8b` par défaut et `32b`. Une opération à la fois sur le service local, port 11434. Pendant `running`, demandez `poll`. La progression `completed/total` porte sur le fichier courant. |
| `paint3d.semantic_views` | Avec `folder` absolu neuf, écrit quatre rendus sans étiquette, leurs identifiants RGB et `regions.json`. Voir le script facultatif `sdk/examples/semantic_segments.py`. |

Pour une classification, gardez le même découpage et avancez par pages de 12 régions, au maximum 24 par requête. Seules les pièces suffisamment visibles peuvent recevoir un numéro. Les réponses incertaines ou omises figurent dans `uncertain`. Les identifiants inconnus ou dupliqués sont refusés. La classification ne modifie aucun matériau. Exemple de paramètres pour `paint3d.studio` après relecture des rôles et remplacement de l’empreinte par celle de l’analyse en cours.

```json
{
  "mode": "semantic",
  "planes": false,
  "fingerprint": "empreinte du mesh",
  "assignments": [{"id": 1, "role": "door"}, {"id": 2, "role": "handle"}],
  "threshold": 0.6,
  "functional": true,
  "age": 9,
  "dryRun": true
}
```

#### Construire et vérifier les matériaux

Examinez `recipe.layers` avec `dryRun=true`, puis appliquez avec `dryRun=false`. Si `baking` est vrai, attendez la fin de `paint3d.bake` avec `action=status`, `kind=smart_masks`. Les paramètres communs sont `seed`, `frequency`, `age` en années de 0 à 120, `moisture` et `light` de 0 à 1, et `temperature` de −40 à 70 °C. L’âge est un réglage artistique.

| Mode de `paint3d.studio` | Effet et réglages |
| --- | --- |
| `semantic` | Matériaux par rôle et traces selon l’âge. Les poignées se polissent, les pistons et rails présentent des pistes de frottement, les pivots retiennent la graisse et les échappements se colorent sous la chaleur. `functional=false` conserve les matériaux seuls. |
| `hatches` | Trappes, feuillures, grilles et verrous sur les plans. Active le POM sans modifier le mesh. Activez le canal Hauteur et désactivez la glace. Réglez `pomScale` entre 0,001 et 0,15. |
| `vascular` | Choisissez `network` parmi `veins`, `roots`, `ribs`. Les branches rejoignent le réseau par les arêtes soudées. La densité du maillage limite la finesse de la ramification. |
| `ecosystem` | La mousse, les lichens et les champignons occupent progressivement l’espace disponible selon le climat et l’orientation. À l’âge zéro, seul le substrat est visible. |
| `biomech` | Alliage, membranes, tendons, carapace et excroissances. |
| `collection` | Un graphe procédural éditable réutilise le profil sur plusieurs meshes. Le nom du mesh et la graine pilotent les variations. |

En modes `collection`, `hatches` et `biomech`, l’âge module ensemble peinture dégradée, corrosion et dépôts. La colonisation dépend de l’humidité. Utilisez `colonize=false` pour la désactiver hors du mode `ecosystem`. Pour garder la même identité, réutilisez le même objet `profile`. `paint3d.reference` accepte `images`, une liste de 1 à 8 chemins absolus PNG ou JPEG, au maximum 8 192 px par côté et 64 Mo chacun. La palette linéaire, le grain, le motif et l’orientation dominante sont estimés. Ajustez `roughness` et `metallic`, fournis comme hypothèses. `detailCm` utilise une densité UV moyenne et `unitToCm` indique les centimètres par unité source, 100 par défaut. La fréquence finale est limitée à 128 répétitions.

- `decal.scatter` accepte `sign` à la place de `path`. Choisissez `serial`, `warning`, `arrow` ou `code`. Le texte accepte A à Z, chiffres, espaces, tiret et point d’exclamation, dans la limite de 24 caractères suffixe inclus. Les matrices sont décoratives. Sans taille imposée, les marques peuvent rétrécir pour tenir sur les plans libres et éviter les grilles de la dernière pile de trappes.
- `paint3d.growth` écrit `Growth.obj` et `Growth.mtl` dans un nouveau dossier absolu `folder`, dans le repère du mesh source. Choisissez `kind` parmi `roots`, `veins`, `ribs`, `crystals`, `coral`, `spines`, `nodules`, `filaments`. `size` est normalisée, `growth` varie de 0 à 1. Pour les réseaux, `count` demande des terminaisons et le résultat compte les segments. `dryRun=true` évite l’écriture.
- `paint3d.review` signale les contrastes aux coutures UV, les répétitions par corrélation, les problèmes d’échelle, les décalques hors surface ou superposés et les métallisations suspectes. Les suggestions de `findings` sont à vérifier dans `paint3d.preview`. Le contrôle laisse le projet intact.

### Morphologie et assemblages

Dans **Calques 3D → Cartes PBR et masques → Morphologie et assemblages**, lancez l’analyse puis choisissez la matière à ajouter. Les piles restent éditables et s’annulent en une fois. Dans l’outil Décalque, choisissez une image, passez en mode projeté ou mesh et ouvrez **Placement automatique**.

- `paint3d.features` analyse le mesh actif sans le modifier. `limit` borne les exemples par catégorie (0 à 128). Les comptes portent sur les segments, plusieurs segments peuvent représenter une seule soudure. `named` signale un indice dans le nom, `concave` un pli rentrant, `interface` une jonction et `nearContact` une proximité entre composants disjoints. Un pli ou un changement de slot peut donner un faux positif. Les surfaces sont regroupées par plan, pièce et slot.
- `decal.scatter` reçoit le chemin absolu `path` d’une image ou d’un préréglage. Avec `dryRun=true`, contrôlez les positions, les normales et le nombre trouvé, puis rejouez la même demande avec `dryRun=false`. Les dimensions et la marge sont normalisées. Une seule dimension conserve les proportions de l’image. Par défaut les surfaces visibles sont prioritaires et les décalques sont répartis sur des plans distincts avant de réutiliser un plan. Avec `facing="view"`, filtrez les normales par la direction de la caméra. Pour viser la face supérieure, utilisez `facing="+Y"` et `minDot=0.9`. `part` est un indice à partir de zéro. Les empreintes doivent tenir dans le plan, éviter les trous et garder leurs distances avec les autres décalques. Le nombre demandé est un maximum.
- `paint3d.generate` accepte une seule pile morphologique commune dans `materials`. `paint3d.smart_material` l’applique aussi avec `action="apply"` et `name`. Réglez `seed` et `frequency` (0,1 à 10). Les masques partagent les détails sur les UV superposés. Préférez un atlas sans recouvrement, carré et de 4 096 px maximum. Les canaux Hauteur et Rugosité permettent de conserver le relief et les variations de surface.

| Pile | Masques modifiables par `paint3d.generator` |
| --- | --- |
| `adaptive_panels` | `panels`, `technical`, `joint`, `weld`, `assembly` |
| `layered_skin` | `veins`, `tissue`, `pores` |
| `dermal_scales` | `scales`, `fibers` |
| `fibrous_tissue` | `tissue`, `fibers`, `veins` |
| `living_rock` | `moss`, `lichen`, `fungi` |

Les fibres suivent la direction où la normale varie le moins. Là où les courbures sont équivalentes, l’orientation se stabilise par projection d’un axe et lissage. Les trois masques de croissance utilisent l’occlusion, la pente et la courbure. Réglez `moisture` et `growth` de 0 à 1. Pour les masques isolés, cuisez `smart_masks` au préalable. Si une pile renvoie `baking=true`, attendez la fin avec `paint3d.bake`, `kind="smart_masks"`, `action="status"` avant l’export.

`paint3d.fungi` génère aussi des champignons 3D indépendants de la texture. Testez `{"count":48,"size":0.065,"up":"+Y","growth":0.8,"moisture":0.7,"seed":42,"dryRun":true}`. Pour écrire, fournissez un nouveau dossier absolu `folder` et désactivez `dryRun`. Les fichiers OBJ et MTL reprennent le repère source, avec des matériaux pour le pied, les lamelles et le chapeau. La géométrie est séparée du projet. Les positions des pieds sont calculées sur les triangles et ne reproduisent pas chaque point du masque.

`paint3d.finish` avec `preset="layered_skin"` expose `epidermisCm`, `dermisCm`, `melanin`, `blood` et la portée profonde `depthCm`. Le rendu GPU utilise une approximation de diffusion colorée. Le viewport emploie `thicknessCm` ou le masque d’épaisseur. Le path tracing mesure le trajet sur les volumes fermés avec la conversion `unitToCm`. Le manifeste Unreal contient `material.skinProfile`. Le parent livré utilise une diffusion simplifiée et signale les effets à reproduire dans un shader personnalisé.

### Finitions et éclairage

`paint3d.finish` initialise les profils `standard`, `ice`, `frost`, `wax`, `resin`, `skin`, `organic`, `nacre`, `glass` ou `amber`. Un appel sans `preset` modifie seulement les paramètres fournis. La réfraction dépend de `transmission` et de `ior`. `absorption` donne les trois fractions de lumière transmise à la distance `absorptionCm`. Le raster réfracte l’environnement selon `thicknessCm`. Le path tracing mesure le trajet dans un volume fermé et applique la loi de Beer-Lambert. `unitToCm` vaut 100 par défaut pour une source en mètres. Utilisez 1 pour des centimètres. En raster, la diffusion utilise `thicknessCm` ou le masque d’épaisseur de `paint3d.ice` actif. Le profil de glace paramétrique QANGA reste indépendant du préréglage visuel. `selfShadow` règle l’auto-ombrage POM de la lumière principale en raster. `depthOffset` écrit la profondeur du relief dans le tampon de profondeur. Les silhouettes du maillage restent inchangées.

`paint3d.preview` accepte `renderer=raster` et `renderer=pathtrace`. Le second utilise les canaux PBR du projet et accepte `samples`, `bounces`, `denoise` et `floor`. Le path tracing prend en charge le vernis, le film, le givre, une approximation du microrelief et la diffusion simple sur volumes fermés. Le path tracing GPU du projet applique le POM et jusqu’à 32 décalques mesh ou projetés. Réglez `parallax=false` pour comparer à caméra constante. L’anisotropie, l’écriture de profondeur et l’auto-ombrage directionnel du POM restent propres au raster. `studio` accepte `scene`, `neutral`, `softbox`, `grazing` ou `rim`. En raster, `supersample` de 1 à 4 règle le nombre d’échantillons par axe. Le rendu interne est limité à 4096 px par axe. Pour comparer à cadrage constant, fixez la caméra, l’exposition, `lightYaw`, `lightPitch` et `lightIntensity`. Le résultat contient les réglages effectifs. En raster, `viewChannel` vaut 0 pour le rendu, 1 pour la couleur, 2 pour la rugosité, 3 pour le métal, 4 pour la normale et 8 à 11 pour les cartes de cuisson.

`paint3d.export_unreal` accepte `shareTextures`, `colorCompression`, `maxSize` et `mipBias`. Le champ `delivery` distingue les cartes précalculées, les paramètres dynamiques, les effets ignorés et les éléments à vérifier. Les parents Surface1 utilisent le modèle Clear Coat ou Subsurface selon le profil. Le film coloré est une approximation sur la couleur de base. Le POM des parents Surface1 applique une occlusion directionnelle à l’AO selon `POMLightDirectionWS`, réglable dans l’instance. Activez `detail=true` dans `paint3d.export_unreal` pour obtenir le parent Surface2 avec les contrôles `DetailScale`, `MicroRelief`, `Variation` et `VariationSeed`. Les parents existants restent inchangés. Le détail triplanaire est précalculé dans les textures.

`paint3d.export_gltf` publie un atlas, un fichier binaire et `Model.gltf` dans un dossier neuf. Fournissez `unitToCm`. Les décalques, le POM et la diffusion nécessitent un traitement distinct dans le moteur cible.

### Usure et masques de géométrie

Lancez `paint3d.bake` avec `action=start` et `kind=smart_masks`, puis suivez `action=status` pour le même type. Vérifiez `mapsReady` après la fin de la cuisson. Créez un remplissage avec `paint3d.material`, puis passez son identifiant à `paint3d.generator` dans `material`. Les types disponibles sont `edge`, `cavity`, `dust`, `gradient`, `occlusion`, `noise`, `thin`, `full`, `streaks` et `anchor`. Réglez la seconde fréquence avec `detailScale` et `detailMix`. Les coulures suivent `direction` et `streakLength`. Une ancre demande le matériau `source`, un `channel` (-1 pour le masque), un `radius` et le mode `anchor` (0 intérieur, 1 bord, 2 autour, 3 extérieur). Les boucles sont refusées. Les réglages suivent l’éditeur, notamment `seed`, `amount`, `scale`, `noise`, `contrast`, `direction` et `invert`. Deux faces ayant les mêmes texels partagent la même usure.

Utilisez un seul sélecteur pour `paint3d.mask_preview`. Le résultat est un PNG privé à récupérer via `download`.

| Sélecteur | Données |
|---|---|
| `id` | Correction isolée après réglage des niveaux |
| `channel` | Canal brut r, g, b ou a de la carte importée |
| `material` | Masque d’un remplissage |
| `smartMap` | ao, convexity, concavity ou relativeThickness issus de la cuisson |

Avec `channel`, ajoutez `x` et `y` en pixels depuis le coin supérieur gauche pour lire `settings.value`. Sur le canal alpha du profil de glace, `settings.thicknessCm` est calculé avec l’alpha réellement encodé et `settings.saturated` indique si la valeur a atteint 1.

### Contrôler une sculpture et une reprise locale

Pour deux meshes avec les mêmes UV par coin de triangle et dans le même ordre, lancez `paint3d.analyze` sur la nouvelle géométrie avec `beforeMesh` pointant sur l’ancienne. Utilisez les mêmes unités dans les deux fichiers. `densityChange` donne le rapport des densités linéaires après / avant et les faces extrêmes. Dans `density.png`, le gris marque une densité stable, le rouge une baisse de moitié et le bleu un doublement. Le magenta identifie une géométrie dégénérée. `maxAnisotropy` compare l’étirement maximal à l’étirement minimal sur une même face. Une déformation à aire constante peut donc rester visible dans cette mesure.

Pour une retouche limitée, donnez à `paint3d.reproject` un `selectionMask` PNG et un `baselineFolder` contenant les cartes cibles actuelles nommées par rôle, par exemple `baseColor.png`, `normal.png` (DirectX) et `orm.png`. Les dimensions doivent correspondre à la sortie. Un rouge de 128 ou plus autorise la reprise sur les texels atteints sans recouvrement. Le masque, les zones manquées et les recouvrements sont contrôlés avant publication. Le résultat conserve les autres pixels de la référence et indique `local.maps.<rôle>.changedOutsideSelection`. Contrôlez `diagnostic.png` et les sorties avant d’importer. Le lot laisse ces reprises en attente sauf avec `apply=true`.

### Glace opaque

Le profil `qanga.ice.v1` interprète R comme la courbure centrée sur 0,5, G comme l’orientation locale, B comme la hauteur et A comme une donnée d’épaisseur. La traversée en cm vaut `A × A × spanCm × Scale`, avec un facteur d’échelle uniforme. La cuisson standard Paint 3D conserve sa propre convention AO, convexité, concavité et épaisseur relative.

- `paint3d.ice` accepte `maskSource=COLOR_0` pour un glTF RGBA complet ou `maskSource=masks` pour une carte RGBA associée explicitement. Dans ces deux cas, indiquez `spanCm`. Un attribut absent ou partiel est signalé, sans blanc de remplacement.
- Pour `maskSource=cvmesh`, fournissez le chemin absolu `companion`. Les positions glTF en mètres, les doublons de couture et les triangles sont comparés aux données en centimètres du compagnon Z haut. La portée est mesurée. Les conflits UV sont refusés par défaut. Après examen du nombre de texels concernés, `overlapPolicy=first` conserve la première face et inscrit l’avertissement dans le manifeste.
- Ajustez `ScatterStrength`, `DepthCm`, `TransmissionTint` (RVB linéaire), `Scale` et `mipBias` (0 ou 1). Comparez deux `paint3d.preview` à caméra fixe avec `scatter` faux puis vrai. Le rendu raster est une approximation. La taille cible et le nombre de mips autorisés sont des calculs, sans mesure de résidence GPU.
- Le plugin ShaderixelLink correspondant crée le parent opaque partagé `M_ShaderixelIce` et une instance par sujet. Le profil de diffusion exclut le POM actif, la découpe et un parent personnalisé. Pour un matériau standard, conservez la glace désactivée.

#### Prévalidation et inspection

```python
options = {"companion": "D:/Etude/C18.cvmesh", "assetId": "C18"}
etat = call("paint3d.ice_validate", options)
if etat["valid"]:
    # Après ouverture du GLB correspondant, toujours sans modification.
    mesure = call("paint3d.ice_validate", {**options, "size": 4096, "Scale": 1})
    if mesure["valid"] and mesure["projection"]["conflicts"]:
        paire = mesure["projection"]["conflicts"][0]["faces"]
        vue = call("paint3d.preview", {"faces": [paire[0]["triangle"]], "islands": True, "viewChannel": 20})
```

Sans projet, le contrôle d’un `.cvmesh` renvoie `valid`, les empreintes des positions, de la topologie et des données, les minima et maxima par canal, les comptes et les premiers indices depuis zéro. `firstValue` conserve la valeur précise, y compris les valeurs non finies sous forme de texte. Le champ `assetId` est une étiquette de la recette. `project=true` vérifie la correspondance des sommets et triangles avec le mesh actif et la validité des UV. `size` déclenche aussi une projection de contrôle. Les erreurs de données sont dans `code` et `message`. Vérifiez `valid` même si l’appel MCP a réussi.

La tolérance par défaut est nulle. `repairRoundoff=true` simule le bornage dans `paint3d.ice_validate` et l’applique sur la copie en mémoire dans `paint3d.ice`. La limite est 0,000001 autour de [0,1]. Le fichier reste intact. Les valeurs non finies et les écarts supérieurs restent bloquants. Les écarts réparés sont tracés dans `maskProfile.validation`.

`projection.conflicts` contient les coordonnées, le point équivalent à 2K, les canaux dont les octets diffèrent de plus d’une unité et la première paire de faces en conflit. Les épaisseurs sont décodées depuis l’alpha quantifié. Utilisez `offset` avec `nextOffset` et `limit` pour parcourir les pages. `requiresFirstPolicy` indique si une décision est nécessaire pour l’import. `paint3d.analyze.overlaps` mesure les recouvrements géométriques des UV à sa propre résolution. Ces deux compteurs ont des sens différents.

`paint3d.info.effectiveDiffusion` décrit le raster, le path tracing et les parents Unreal standards. `paint3d.ice` accepte `diffusionSource` avec `auto`, `ice` ou `finish`. Le mode automatique conserve la priorité historique de la finition si elle définit `scatter`. Sinon le raster et l’export utilisent le profil actif. `ice` impose sa profondeur, son intensité et sa teinte dans les trois modes. Le path tracing mesure le trajet dans la géométrie fermée. Il utilise la finition dans le mode automatique. Le raster et le parent masqué conservent le masque d’épaisseur de glace. `paint3d.preview` accepte les vues isolées 2 (rugosité), 17 (épaisseur linéaire entre zéro et `whiteCm`), 18 (givre), 19 (poids RVB de diffusion), 20 (damier UV). `faces` accepte les indices de triangles du projet. `islands=true` étend la sélection aux faces reliées par des arêtes indexées partagées. Le cadrage et la sélection sont temporaires.

Après réouverture, `embedded` indique les cartes encore proposées par le slot GLB pour un nouvel import. Lisez `resources` pour vérifier la présence réelle des pixels dans les surfaces ou dans les PNG du document. `sources` conserve la provenance. Un compagnon manquant peut empêcher de refaire la cuisson sans bloquer la lecture du masque déjà stocké.

## Peau d’un personnage à partir de photos

Ces fonctions marchent sans fenêtre, sans carte graphique et sans connexion. Le JSON passe par l’entrée standard :

```powershell
Get-Content demande.json -Raw | .\ShaderixelCli.exe --headless invoke character.project_photos -
```

`--headless describe character.project_photos` affiche les paramètres. Chaque appel écrit dans un nouveau dossier (`output`) et n’écrase rien. Deux appels identiques donnent les mêmes fichiers. Les textures peuvent être rectangulaires, jusqu’à 16384 px par côté.

Quatre réglages décrivent le modèle. Donnez les mêmes à chaque étape : `mesh`, `mesh_up` (`y` ou `z`), `unit_to_cm` (100 par défaut en glTF et FBX, 1 en OBJ) et `origin`, le point entre les yeux en centimètres. `origin` permet de trouver les yeux, la bouche et les joues sans dessiner de masque.

| Étape | Fonction | Ce qu’elle écrit |
| --- | --- | --- |
| 1. Projeter les photos | `project_photos` | `couleur.png`, `confiance.png` (ce que les photos montrent), `source.png` (quelle photo sert où) |
| 2. Retirer la lumière | `flatten_light` | `couleur.png`, `lumiere.png` |
| 3. Remplir ce qu’aucune photo ne montre | `fill_unseen` | `couleur.png`, `confiance.png`, `origine.png` |
| 4. Lire le relief et la brillance | `derive_maps` | `relief.png` (DirectX), `brillance.png` |
| 5. Nettoyer les yeux et la bouche | `clean_openings` | `couleur.png`, `relief.png`, `brillance.png`, `oeil_ferme.png` |
| 6. Contrôler | `review` | `planche.png`, et dans `report.json` chaque mesure avec sa limite |
| 7. Remplacer les textures d’un projet Unreal | `update_unreal_textures` | `textures/`, `Textures.py` |

```json
{"mesh":"D:/Visage/tete.obj","mesh_up":"z","origin":[0,0,0],"views":"D:/Visage/photos.json",
 "masks":{"face":"D:/Visage/cheveux_face.png"},"width":4096,"height":4096,"output":"D:/Visage/1_projection"}
```

- `masks` est blanc là où une photo ne montre pas de peau : cheveux, vêtements, bijoux, fond. Un `gain` signalé dans le rapport indique presque toujours un masque oublié ou un calage faux.
- `delight_photo_uv` accepte `ai=false`. Il enchaîne alors les étapes 2 et 3 sans ComfyUI.
- `clean_openings` ne change rien à plus de `reach_cm` (0,5 cm par défaut) d’un œil ouvert. Augmentez cette valeur si de longs cils restent visibles.

### Composer un visage avec plusieurs personnes

`blend_zones` demande des têtes qui partagent les mêmes UV. La teinte vient d’une seule personne pour tout le visage (`tone_from`, la base par défaut). Le détail de chaque zone vient de son donneur.

```json
{"mesh":"D:/Visages/tete.obj","mesh_up":"z","origin":[0,0,0],"base":"D:/Visages/A/5_propre",
 "donors":[{"zone":"nose","folder":"D:/Visages/B/5_propre","weight":1}],"tone_from":"D:/Visages/A/5_propre","output":"D:/Visages/A_nez_B"}
```

Une zone est un nom (`eyes`, `brows`, `nose`, `mouth`, `cheeks`, `forehead`, `ears`), un PNG peint sur les UV ou `{center, radius}`. Pour reprendre une zone de MeshShade, exportez son masque en PNG sur les UV. Les sourcils, la barbe et les grains de beauté ne sont jamais coupés en deux. Relancez ensuite `clean_openings` sur le résultat pour obtenir ses paupières fermées.

### Mettre à jour les textures d’un projet Unreal

Le fichier `names` dit quelle carte remplace quelle texture :

```json
{"schema":"shaderixel.unreal_textures.v1","folder":"/Game/Peau",
 "maps":{"color":{"asset":"T_Photo","srgb":true},"normal":{"asset":"T_Pores","srgb":false}}}
```

La fonction prépare le dossier et ne lance jamais Unreal. Dans l’éditeur ouvert, tapez `py "D:/Sortie/Textures.py"`. Sans fenêtre et sans carte graphique, lancez `python Textures.py --project D:/Jeu/Jeu.uproject`. Le script contrôle toutes les textures avant d’en changer une, garde les anciens fichiers dans `avant/`, conserve noms, liens et réglages, puis vérifie le résultat. `--revert` remet l’état précédent.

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

`paint3d.preview_parts` montre la matière du projet sur de vraies pièces, sans les ouvrir ni rien modifier. Une seule planche PNG réunit jusqu’à 8 modèles, 6 vues et 4 projets ouverts, à caméra et lumière identiques.

```json
{
  "parts": [
    {"path": "D:/Models/Cabine.glb", "slots": ["Acier_peint"]},
    {"path": "D:/Models/Dalle.glb", "slots": [0], "period": 0.75}
  ],
  "views": [{"yaw": 0.7, "pitch": 0.35}, {"frame": "material", "zoom": 4}],
  "studio": "grazing"
}
```

- `slots` désigne les matériaux qui reçoivent la matière, par nom ou par indice. Sans cette liste, tout le modèle la reçoit. `others` garde les autres matériaux d’origine (`source`), les passe en gris (`neutral`) ou les masque (`hidden`).
- L’échelle vient des UV et de la répétition `KHR_texture_transform` du modèle. `uv: "mesh"` ignore cette répétition. `period` impose la taille réelle d’un motif en mètres et `repeat` multiplie les répétitions. Un fichier OBJ est lu en mètres, sauf avec `unitMeters`.
- Contrôlez `metersPerRepeat` et `texelsPerMeter` dans `settings.parts[].materials`. `settings.cells` donne la position et la caméra de chaque case.
- `frame: "material"` cadre les faces testées et `zoom` rapproche la caméra. `documents` compare plusieurs projets ouverts, éclairés comme le premier.
- Les motifs très répétés sont réduits avant le rendu pour éviter le scintillement. Le rendu est un raster. Les décalques et la glace, liés au maillage du projet, ne sont pas repris. Cette vue convient aux matières répétables, pas à un atlas peint pour une autre pièce.

Avec `showWindow: true`, les pièces s’ouvrent aussi dans la fenêtre **Essai sur pièces** pour l’utilisateur. Dans l’interface, utilisez **Essai sur pièces...** dans la vue 3D ou **Fichier → Essayer la matière sur une pièce...**.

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

`shaderixel.render` renvoie `reference.uri` vers un PNG privé. `ShaderixelCli.exe download URI sortie.png` récupère tous les morceaux et écrit le fichier choisi. Un fichier existant est refusé, sauf avec `--overwrite` à la fin. Les clients MCP peuvent lire `resources/read` et suivre `firstUri` puis `nextUri`. Le stockage temporaire conserve les résultats jusqu’à 15 minutes dans la limite de ses quotas. Il utilise jusqu’à 64 Mio en mémoire et, si activé, 512 Mio sur disque, avec bascule à partir de 1 Mio. Un URI expiré ne rejoue aucune opération.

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
