# Traitement Paint 3D par lot sous Windows

Le script `paint3d_batch.py` utilise Python 3 et sa bibliothèque standard. Il lit les reçus CyInstaller, vérifie la capacité `paint3dBatch` du CLI et lance le Shaderixel installé dans un processus masqué avec un profil temporaire. Chaque appel cible son PID. L’éditeur interactif et ses documents restent indépendants. Les traitements GPU nécessitent une session graphique.

> Pour un nouveau script, partez plutôt du module `SDK/python/shaderixel.py`. Il lance le même Shaderixel masqué, donne accès à toutes les opérations (`sx.surface.generate(...)`, `sx.paint3d.new(...)`) et ne demande aucune dépendance. `ShaderixelCli --headless run '@etapes.json'` rend le même service sans Python. `paint3d_batch.py` reste utile pour traiter une liste de travaux avec reprise après échec.

## Personnages et packs de peau

Les quatre opérations `shaderixel.character.*` acceptent les mêmes paramètres dans le registre MCP de l’éditeur et dans `ShaderixelCli --headless`. La seconde forme exécute les calculs sur le CPU, sans éditeur, fenêtre ni serveur MCP. Le registre de l’éditeur utilise les droits de modification et d’accès aux fichiers. Choisissez un dossier de sortie absolu et inexistant pour chaque opération. Le pack apparaît une fois toutes les écritures terminées.

```powershell
$cli = '.\ShaderixelCli.exe'
& $cli --headless list
& $cli --headless describe shaderixel.character.generate_skin

@{ output='D:/Rendus/Ada/Base'; resolution=2048; style='realistic'
   dna=@{seed=28; skin=@{melanin=0.46; hemoglobin=0.37; poreDepth=0.52}
         eyes=@{irisPrimary=@(0.21,0.42,0.58); pupilScale=0.34}} } |
  ConvertTo-Json -Depth 6 | & $cli --headless invoke shaderixel.character.generate_skin -

@{ output='D:/Rendus/Ada/Yeux'; resolution=2048; style='stylized'
   dna=@{primary_color=@(0.2,0.38,0.4); limbal_ring=0.65; radial_fibers=0.75} } |
  ConvertTo-Json -Depth 6 | & $cli --headless invoke shaderixel.character.generate_iris -

@{ output='D:/Rendus/Ada/Final'; source='D:/Rendus/Ada/Base'; eyes='D:/Rendus/Ada/Yeux'
   unrealFolder='/Game/Personnages/Ada'; profile='skin_sss_wrinkles' } |
  ConvertTo-Json | & $cli --headless invoke shaderixel.character.export_cychar_textures -
```

`generate_skin` produit quatre tuiles carrées de 2048, 4096 ou 8192 pixels. Pour les aperçus, indiquez 128, 256, 512 ou 1024. Les couleurs DNA sont des triplets RVB linéaires. Les noms plats des effets Slang et les paramètres de matériau `dna.skin` et `dna.eyes` de CyDNA sont acceptés. Chaque paramètre se fournit une seule fois. La graine des effets va de 0 à 65535. L’entrée attend des valeurs JSON. L’application appelante lit le binaire `.cydna` avec le codec CyDNA.

- `style` accepte `realistic` et `stylized`. En son absence, `skin.styleMode` sélectionne le mode réaliste (0), stylisé (1 ou 2) ou un mélange (3, piloté par `skin.stylizeBlend`).
- Les UV locales ont leur origine en haut à gauche. Par défaut, le visage et l’iris sont centrés. Activez `dna.calibration_uv` pour les sphères de `cydna_calibration_humanoid_v1` dont l’avant est sur la couture U=0/1. Pour un autre dépliage, adaptez les coordonnées de `ChUv` dans `shaders/character.hlsli` et recompilez le CLI.
- `export_cychar_textures` assemble le dossier `source` et les éventuels remplacements `head` et `eyes`. Les dossiers doivent avoir la même résolution et le même dépliage. Chaque opération renvoie le chemin `manifest`, le nombre `tiles` et la résolution.

### Photo UV et ComfyUI

Dans **Génération IA**, sélectionnez **ComfyUI (local)** puis **Photo UV vers peau PBR canonique**. Le parcours utilise son propre graphe. Le même traitement s’exécute en ligne de commande.

```powershell
@{ output='D:/Rendus/Ada/Tete'; photo='D:/Sources/Visage.png'; visibility='D:/Sources/Visibilite.png'
   checkpoint='mon_modele.safetensors'; endpoint='http://127.0.0.1:8188'; stylize=$false } |
  ConvertTo-Json | & $cli --headless invoke shaderixel.character.delight_photo_uv -
```

Fournissez un checkpoint ComfyUI déjà installé ou le `modelId` d’un fichier local prêt dans CyModelHub et visible sous le même nom dans ComfyUI. Shaderixel ne lance aucune installation. Les deux PNG 8 bits doivent être carrés, de même taille, entre 64 et 8192 pixels, et divisibles par huit. Le masque indique en blanc les zones visibles et en noir les zones à compléter.

Shaderixel utilise l’alpha comme masque d’inpainting, réinjecte les pixels visibles, atténue les écarts d’éclairage et les reflets puis lance la passe de dé-éclairage image à image. `stylize` ajoute une passe à faible force. Les cartes de relief, cavité et diffusion combinent les variations locales de l’albédo et les paramètres procéduraux. Le résultat dépend du checkpoint et de la mémoire disponible dans ComfyUI. Vérifiez le placement des traits et des marques sur le modèle. Ajoutez `head='D:/Rendus/Ada/Tete'` à l’assemblage pour remplacer la tête procédurale.

### Contrat de textures et Unreal

Le manifeste JSON `textures.cychar` utilise le format d’échange Shaderixel `shaderixel.cychar.textures.v1`. Il décrit les textures uniquement. La compatibilité avec le lecteur final de CyCharStudio reste à confirmer. Chaque entrée de `tiles` contient `udim`, `name`, `style` et `maps`. Les chemins sont relatifs au dossier du manifeste.

| Carte PNG 8 bits | Interprétation |
| --- | --- |
| Albedo | RGB sRGB |
| Normal | Normale tangente DirectX linéaire |
| ORM | Occlusion, rugosité, métal, linéaires |
| Cavity, Roughness, Height, SSS | Niveaux de gris linéaires. SSS représente le masque d’épaisseur |
| CompressionNormal, StretchNormal | Normales de détail DirectX de la tête |
| CompressionCR, StretchCR | R cavité, G biais de rugosité centré sur 0,5, B réservé |

Les deux premières textures RGBA correspondent aux huit régions standard de `cykine::WrinkleRegionWeights`. Les régions supplémentaires propres au rig sont laissées à l’application.

| Carte | R | G | B | A |
| --- | --- | --- | --- | --- |
| Regions0 | Front | Glabelle | Patte d’oie gauche | Patte d’oie droite |
| Regions1 | Sillon gauche | Sillon droit | Cou | Lèvres |
| CyDNARegions1 | Sillon gauche | Sillon droit | Lèvres | Cou |

Utilisez `WrinkleRegionWeights` avec CyKine et `GpuDnaWrinkleWeights` avec CyDNA. Les tableaux associent chaque indice à sa carte, son canal et son paramètre Unreal. La gauche et la droite sont celles du sujet.

Exécutez `Skin.py` depuis le dossier du pack dans Unreal Editor avec Python activé. Choisissez un `unrealFolder` distinct par personnage. Le script importe les textures de tête, crée le parent et son instance. `skin_sss_wrinkles` utilise le modèle Subsurface Profile. `subsurfaceProfile` accepte un chemin d’asset optionnel. Pilotez les scalaires `Wrinkle_*` avec les courbes FACS, de 0 à 1 en compression et de 0 à −1 en étirement. `skin_stylized` expose la teinte chaude et la douceur des reflets. L’opération éditeur `shaderixel.effect_graph_unreal` réutilise ces profils avec les textures `T_Head_*` déjà présentes dans le dossier Unreal.

### Peinture et corrections par tuile

Dans Paint 3D, choisissez le mode **Personnage 1001–1004**. Le maillage doit fournir les quatre UDIM ou quatre matériaux nommés Head, Body, Eyes et Mouth, éventuellement préfixés de leur numéro et d’un souligné. Les UV locales identiques sont acceptées entre matériaux. L’option `canonicalCharacter` fixe la résolution par tuile et active la limitation du pinceau. Les matériaux intelligents `Character_Skin_Realistic`, `Character_Skin_Stylized` et `Character_Eye` exposent leurs paramètres dans le panneau Matériaux. Le canal utilisateur 0 reçoit SSS s’il est activé.

Exemple de fichier `paint3d.json` pour le worker GPU.

```json
[{
  "id": "Ada",
  "source": "D:/Sources/Ada.glb",
  "canonicalCharacter": true,
  "resolution": 2048,
  "channels": ["base_color","normal","occlusion","roughness","metallic","height"],
  "steps": [
    {"op":"maps","params":{"characterPack":"D:/Rendus/Ada/Final","characterMask":"Regions0"}},
    {"op":"mask","params":{"name":"Front","udim":1001,"channel":"r","delta":0.08,"blur":4}}
  ],
  "textures": {"gltf":{"atlas":false,"format":"png8","size":"native"}}
}]
```

Pour générer directement sur le maillage, remplacez les deux étapes par `{"op":"smart_material","params":{"name":"Character_Skin_Stylized","dna":{"cheek_blush":0.45}}}`. L’import de cartes sources modifiables conserve les limites de Paint 3D, soit 4096 pixels et 32 Mio par atlas PNG, donc 1024 ou 2048 pixels par tuile. `characterMask` accepte `SSS` (par défaut), `Regions0` ou `Regions1`. Utilisez `udim` dans chaque correction pour limiter le canal et le flou à sa tuile.

### Vérification hors ligne

Pour les tests de packs, configurez le projet avec `SX_BUILD_PROJECT_TESTS=ON` et un interpréteur `Python3_EXECUTABLE` disposant de Pillow. Une fois le CLI compilé, lancez `ctest --test-dir build/character -R shaderixel_character --output-on-failure` en remplaçant le dossier par votre répertoire de compilation. Le test démarre un serveur ComfyUI simulé sur une adresse locale temporaire. Si `slangc` est présent dans le SDK Slang, le second test compile les trois générateurs en DXIL et en SPIR-V.

Sous Windows, avec les deux éditeurs compilés et une session graphique, vérifiez aussi l’isolation des masques sur quatre matériaux partageant les mêmes UV.

```powershell
python -B tools/mcp/test_character_paint.py build/character
python -B tools/mcp/test_character_paint.py build/character --vulkan
```

## Atelier de surfaces et vision locale

Vérifiez `paint3dStudio=1` avec le CLI. Une étape `reference` écrit son profil et le rend accessible aux étapes `studio` du même job. Pour partager une identité entre jobs, remplacez `"profile":"reference"` par le même objet `profile` issu du premier résultat. Ajustez `detailCm`, `variation`, `metallic` et `roughness` si nécessaire.

```json
{
  "id": "Porte",
  "source": "D:/Assets/Porte.glb",
  "resolution": 1024,
  "seed": 41,
  "steps": [
    {"op":"semantics","params":{"limit":12}},
    {"op":"reference","params":{"images":["D:/Refs/Peinture.png","D:/Refs/Coque.jpg"]}},
    {"op":"studio","params":{"mode":"collection","profile":"reference","age":6,"moisture":0.4,"colonize":false}},
    {"op":"studio","params":{"mode":"semantic","profile":"reference","age":6,"threshold":0.6,"dryRun":true}},
    {"op":"decal.scatter","params":{"sign":"warning","count":2}},
    {"op":"review"}
  ],
  "project": true,
  "preview": {"studio":"softbox","supersample":2}
}
```

Pour demander la reconnaissance hybride facultative avec Qwen3-VL déjà présent dans Ollama, vérifiez `paint3dHybrid=1` et insérez cette étape dans `steps`.

```json
{"op":"vision","params":{"action":"classify","variant":"8b","hybrid":true,"context":"auto","offset":0,"limit":12}}
```

Le fichier de résultats de l’étape contient les groupes de pièces visibles, les indices géométriques, les rôles proposés par Qwen et les décisions retenues. Vérifiez `uncertain` et `groups` avant toute application. Omettez `hybrid` pour retrouver les quatre vues classiques. Sans étape `vision`, le lot fonctionne sans Ollama.

Le plan sémantique de cet exemple reste une simulation. Relisez le JSON et retirez `dryRun` pour appliquer les affectations. L’étape `vision` accepte seulement `action=check` ou `action=classify`. Téléchargez d’abord la variante choisie depuis l’atelier avec Ollama. Pour une validation manuelle, reportez `fingerprint`, `planes` et les `assignments` vérifiées dans les paramètres de `studio`. Pour automatiser cette reprise dans le même job, précisez `"useVision":true`. Le lot retient alors les résultats du dernier appel de classification, sans validation humaine.

Une étape `{"op":"growth","params":{"kind":"coral","size":0.04,"count":20}}` produit un OBJ et un MTL séparés. Une étape `review` examine les surfaces du document et écrit les suggestions en JSON. La propriété de job `review` sert à rendre une planche de comparaison.

### Segmentation externe facultative

Ajoutez une étape `{"op":"semantic_views","params":{"planes":true}}`. Elle écrit quatre couples de PNG à 640 × 640 px et un manifeste. Pour traiter un seul concept avec [SAM 3](https://huggingface.co/facebook/sam3), préparez localement les poids au format Transformers et les dépendances PyTorch, Transformers avec prise en charge de SAM 3, Pillow et NumPy. Le script charge seulement un répertoire local. Il accepte aussi quatre masques déjà produits, nommés `mask-0.png` à `mask-3.png`, en blanc sur fond noir. Cette voie requiert uniquement Pillow et NumPy.

```powershell
python semantic_segments.py D:/Sortie/Porte/01-semantic_views handle --weights D:/Modeles/SAM3 --prompt "door handle" --out D:/Sortie/poignees.json
python semantic_segments.py D:/Sortie/Porte/01-semantic_views door --masks D:/Masques --out D:/Sortie/portes.json
```

Le ratio de pixels couverts est calculé par région sur toutes les vues visibles, avec un seuil par défaut de 65 % et un minimum de 64 pixels. Vérifiez le JSON avant de le passer à `paint3d.studio`. Les propositions restent en simulation. Une région fusionnée peut demander un redécoupage.

## Analyser la forme et générer des détails

Vérifiez que le CLI expose `paint3dMorphology=1`. Une demande abrégée avec `mesh` accepte par exemple `"materials":["living_rock"],"growth":0.8,"moisture":0.7,"frequency":1.2`. Pour une suite détaillée, utilisez `source` et `steps`.

```json
{
  "id": "Panneaux",
  "source": "D:/Assets/Coque.glb",
  "seed": 59,
  "resolution": 2048,
  "steps": [
    {"op":"features","params":{"limit":8}},
    {"op":"smart_material","params":{"name":"adaptive_panels","frequency":1.2}},
    {"op":"decal.scatter","params":{"path":"D:/Assets/Marque.png","count":4,"mode":"mesh","height":0.12,"margin":0.02}}
  ],
  "project": true,
  "preview": {"studio":"softbox","supersample":2}
}
```

Le rapport `01-features.json` contient des arêtes candidates et des plans. Le nombre de décalques réellement posés figure dans le résultat de l’étape. Pour une surface organique, indiquez `layered_skin`, `fibrous_tissue`, `dermal_scales` ou `living_rock`. La pile de croissance attend la cuisson des cartes. Une étape `{"op":"fungi","params":{"count":80,"size":0.04,"moisture":0.8,"growth":0.9}}` produit une colonie OBJ et MTL dans un dossier numéroté du lot si des emplacements conviennent.

## Générer les matériaux d’un mesh

Un objet avec `mesh` prépare l’analyse UV, la cuisson, les calques éditables, le projet .sx3d, trois vues de contrôle et un export de matériau Unreal. L’option `audit` et les comparaisons nécessitent Pillow. Le lot conserve les coordonnées UV existantes si elles conviennent. Inspectez les avertissements concernant les superpositions avant de réutiliser les cartes sur le modèle.

```json
{
  "id": "HG42",
  "mesh": "D:/Assets/SM_HG_42.fbx",
  "materials": ["painted_steel"],
  "environment": "marine",
  "wear": 0.18,
  "unitToCm": 1,
  "seed": 427,
  "resolution": 2048,
  "placements": ["Beam01", "Beam02", "Beam03"],
  "budget": {"estimatedSurfaceMiB": 1536, "estimatedBCMiB": 32},
  "audit": {}
}
```

Utilisez `python paint3d_batch.py jobs.json D:/Sorties/Etude01`. Pour caler les matières sur les slots, donnez un identifiant par slot ou laissez le générateur chercher les noms à partir du `style`. Une seule entrée recouvre tout le mesh. Pour une pile détaillée, utilisez `source` et l’étape `{"op":"generate","params":{"materials":["painted_steel"],"wear":0.18}}`. Vérifiez les unités du fichier avant de renseigner `unitToCm`. Les plafonds du budget sont contrôlés avant la création des calques. `validate.overlaps` permet de bloquer la tâche si des UV partagés sont indésirables. Avec `autoUv=true`, utilisez le mesh redéplié dans le moteur, par exemple via `"gltf":{"unitToCm":1}`.

Les placements produisent `placements.json`. Chaque identifiant détermine une graine stable avec la graine du lot. Lors de l’import de contrôle, `verify_unreal.py` crée une instance enfant par placement qui hérite des textures. La seconde passe vérifie l’héritage et les valeurs de `Variation` et `VariationSeed`. Le script laisse le placement des acteurs dans le niveau au projet Unreal.

### Contrôler et assembler les textures

Utilisez `python surface_tools.py spec.json D:/Sorties/Planche01` avec Pillow et un dossier de destination neuf.

```json
{
  "mode": "trims",
  "size": [2048, 1024],
  "padding": 8,
  "tiles": [
    {"id": "coque", "folder": "D:/Sorties/Etude01/HG42/Unreal"},
    {"id": "joint", "folder": "D:/Sorties/Etude01/Joint/Unreal"}
  ]
}
```

Le mode `trims` répète les bandes horizontalement et `decals` répartit les images en grille. Chaque entrée accepte un dossier contenant un seul matériau .sxmat.json, un décalque .sxdecal.json ou .decal.json, ou un objet `maps` tel que `{"BaseColor":"D:/Textures/A.png","Opacity":"D:/Textures/M.png"}`. Les rôles doivent coïncider entre les entrées. Le format .sxdecal.json a priorité sur le .decal.json du même dossier pour conserver la carte de hauteur. L’atlas assemble les pixels bruts. Conservez la convention de normale, les réglages de POM et l’opacité d’instance au moment de créer le matériau dans le moteur. `sheet.json` donne les rectangles en pixels avec borne supérieure exclue et les UV aux centres des texels de bord, origine en haut à gauche. Les marges prolongent les pixels voisins. Vérifiez le dernier niveau de mip utilisé dans le moteur.

Avec `{"mode":"audit","folder":"D:/Sorties/Etude01/HG42/Unreal","options":{"seamless":true}}`, le rapport examine les cartes absentes, les dimensions, les normales, le métal, la mémoire compressée indicative et les différences aux bords. Réservez `seamless` aux textures répétables. Les alertes invitent à examiner les cartes.

Pour comparer deux captures de même taille, fournissez `{"mode":"compare","reference":"D:/Captures/UE.png","candidate":"D:/Captures/SX.png"}`. Le rapport indique les erreurs absolue moyenne et quadratique moyenne sous racine sur les octets RVB. L’image `difference.png` amplifie les écarts par quatre. Dans un lot, `unrealReference` accepte le chemin d’une capture Unreal et la compare à la première vue produite. Faites correspondre caméra, éclairage, exposition et traitement des couleurs avant de tirer des conclusions.

## Vérifier les glaces et les dépendances

Pour une étape `ice` avec `maskSource=cvmesh`, le lot vérifie le compagnon avant l’ouverture du mesh et l’allocation des textures. La validation numérique est inscrite dans `jobs.jsonl`, même en cas d’échec. La géométrie et les UV sont contrôlés après chargement.

```json
{
  "id": "ExempleGlace",
  "source": "D:/Etude/Modele.glb",
  "resolution": 4096,
  "timeout": 480,
  "project": true,
  "ice": {
    "maskSource": "cvmesh",
    "companion": "D:/Etude/Modele.cvmesh",
    "assetId": "ExempleGlace",
    "repairRoundoff": true,
    "diffusionSource": "ice",
    "DepthCm": 9.2,
    "ScatterStrength": 0.73
  },
  "saveCorrectedCompanion": true,
  "iceReview": true
}
```

Le bornage doit être demandé explicitement. Les composantes dépassant les bornes de plus de 0,000001 et les valeurs non finies restent bloquantes. La source conserve ses octets. L’option `saveCorrectedCompanion` ajoute une copie dans `Corrected` si une correction a eu lieu et consigne les deux empreintes SHA-256. Après correction de la demande, relancez le lot avec `--retry-failed` pour laisser les sorties validées intactes.

`iceReview` ajoute les vues isolées, l’analyse UV à 2K et un fichier `conflicts.json`. Le lot affiche jusqu’à 96 conflits et inspecte la plus grande différence d’épaisseur de cette liste. Utilisez `paint3d.ice_validate` avec `size` et les pages suivantes pour parcourir les autres. L’exemple conserve le refus par défaut des UV en conflit. Après contrôle, vous pouvez accepter la première face avec `"overlapPolicy":"first"` dans `ice`. La reprise locale via `reproject` avec `selectionMask` et `baselineFolder` reste en prévisualisation tant que `apply` est omis ou faux.

Pour contrôler les cartes après déplacement, lancez `python audit_projects.py D:/Controles/reouverture.jsonl D:/Etude/A.sx3d D:/Etude/B.sx3d --check-paths`. Chaque projet est copié seul dans un répertoire temporaire puis ouvert dans un processus vierge. `missing` indique les cartes manquantes du document. `rebuildUnavailable` recense les chemins locaux devenus indisponibles pour une reconstruction. Le contrôle laisse les sources existantes en place. Il ne garantit pas la portabilité des ressources externes non déclarées ou d’une recette liée à des chemins absolus.

## Préparer les tâches

Écrivez un tableau JSON UTF-8. Utilisez des chemins absolus pour les fichiers et un identifiant unique par résultat. Les valeurs de `preview`, `maps`, `layers`, `corrections`, `ice`, `bake` et `pom` suivent les schémas de l’API Paint 3D. La graine par défaut dérive de l’identifiant. Pour les différentes poses d’une même pièce, donnez à chaque pose un identifiant stable.

```json
[
  {
    "id": "HG_42",
    "source": "D:/Models/SM_HG_42.fbx",
    "resolution": 1024,
    "preserveUvs": true,
    "timeout": 180,
    "bake": {"kind":"smart_masks","size":1024},
    "layers": [
      {
        "fill": {"name":"Usure","roughness":0.72},
        "generator": {"type":"edge","amount":0.52,"contrast":6,"scale":15,"noise":0.18}
      }
    ],
    "preview": {"width":800,"height":600,"quality":1},
    "project": true,
    "unreal": {"materialOnly":true}
  },
  {
    "id": "GardeCorps",
    "source": "D:/Models/GardeCorps.glb",
    "resolution": 4096,
    "maps": {"embedded":true,"masks":"D:/Models/Masques.png"},
    "corrections": [
      {"name":"Cuivre","channel":"r","delta":0.15},
      {"name":"Oxydation","channel":"g"},
      {"name":"Sel","channel":"b"}
    ],
    "project": true,
    "unreal": {"materialOnly":true}
  }
]
```

Choisissez au moins une sortie parmi `preview`, `project` et `unreal`. Le premier exemple illustre les commandes et ne reproduit pas l’atlas de peinture de la pièce. Les faces partageant les mêmes UV reçoivent la même usure. Utilisez un répertoire de résultats neuf.

```powershell
python .\paint3d_batch.py D:\Recettes\lot.json D:\Resultats\Essai01
```

Le fichier `jobs.jsonl` contient les paramètres, les étapes, la progression de cuisson et les erreurs par tâche. Les sorties sont publiées par renommage après réussite de la tâche. Le délai par tâche est en secondes, démarrage du processus inclus. Les appels MCP ont aussi leur propre délai. Ctrl+C interrompt le lot et marque la tâche active en échec. La reprise suivante cible seulement les identifiants dont le dernier état est `failed`. Pour les tâches jamais démarrées, utilisez un nouveau lot.

```powershell
python .\paint3d_batch.py D:\Recettes\lot.json D:\Resultats\Essai01 --retry-failed
```

Pour reprendre un lot interrompu, ou lui ajouter des tâches, utilisez `--resume`.

```powershell
python .\paint3d_batch.py D:\Recettes\lot.json D:\Resultats\Essai01 --resume
```

Une sortie déjà publiée est réutilisée (`reused` dans le journal) si sa recette, ses fichiers d’entrée et toutes ses empreintes sont inchangés. Une sortie incomplète, retouchée ou faite avec une autre recette met la tâche en échec avec la raison, sans rien modifier.

### Modèle à plusieurs matériaux ou à textures répétées

```json
[{"id":"Dalle","source":"D:/Models/Dalle.glb","resolution":4096,"maps":{"embedded":true},"atlas":true,"project":true,"unreal":{}}]
```

`maps.embedded` contrôle la source avant de créer l’atlas. L’import direct demande un seul matériau, sans répétition `KHR_texture_transform`. Dans les autres cas, la tâche s’arrête et indique la cause. `atlas` déplie alors le modèle et y transfère ses matériaux. Livrez le mesh exporté, car les UV changent. `atlas` accepte aussi un objet de réglages `paint3d.reproject`, par exemple `{"padding":16}`.

Le script ne remplace aucun répertoire de résultat existant. Il renvoie le code 1 si une tâche a échoué. Les lectures qui attendent la préparation des shaders sont relancées dans le délai de la tâche. Une écriture dont le résultat est incertain n’est jamais rejouée automatiquement.

## Matière sur les vraies pièces

`parts` montre la matière de la tâche sur d’autres modèles et ajoute `parts.png` aux sorties. Donnez une liste de chemins, une liste de pièces ou les paramètres complets de `paint3d.preview_parts`.

```json
"parts": {
  "parts": [{"path":"D:/Models/Cabine.glb","slots":["Acier_peint"]}, {"path":"D:/Models/Dalle.glb","period":0.75}],
  "views": [{"yaw":0.7,"pitch":0.35}, {"frame":"material","zoom":4}],
  "studio": "grazing"
}
```

`report.json` contient dans `parts` la taille réelle du motif et la densité de texture de chaque matériau. Les modèles comptent dans l’empreinte vérifiée par `--resume`.

## Recettes de production

La commande `ShaderixelCli.exe version` doit indiquer `paint3dBatch=1` et `paint3dRecipes=1`. Utilisez l’installation CyInstaller qui contient cette version du script. Le projet de chaque tâche est créé dans un processus de travail distinct de la session interactive. Les tâches successives utilisent le même processus tant qu’il répond.

Chaque tâche réussie contient un `recipe.json` modifiable et un `report.json` avec la graine, les résultats des étapes, les paramètres de prise de vue et les empreintes SHA-256. Le fichier `review.html` permet d’ouvrir les images en pleine résolution. Les chemins des sources sont absolus. Gardez les originaux et les images de projection à leur emplacement pour pouvoir rejouer la recette.

### Exemple avec de nouvelles UV

```json
[
  {
    "id": "Panneau01",
    "source": "D:/Models/Panneau_low.glb",
    "resolution": 2048,
    "channels": ["base_color","roughness","metallic","normal","occlusion","height"],
    "seed": 71,
    "timeout": 480,
    "validate": {"missRate":0.002,"overlaps":0,"coverage":0.12},
    "steps": [
      {"op":"analyze"},
      {"op":"reproject","params":{"sourceMesh":"D:/Models/Panneau_high.glb","embedded":true,"front":0.04,"back":0.02,"minDot":0.25}},
      {"op":"bake","params":{"kind":"smart_masks","size":1024}},
      {"op":"layer","params":{"key":"wear","fill":{"name":"Arêtes","roughness":0.65},"generator":{"type":"edge","amount":0.42,"detailMix":0.3,"detailScale":68}}},
      {"op":"layer","params":{"fill":{"name":"Oxydation","roughness":0.82},"generator":{"type":"anchor","source":"wear","anchor":2,"radius":6}}},
      {"op":"layer","enabled":false,"params":{"fill":{"roughness":0.78},"generator":{"type":"streaks","direction":"-Y","streakLength":12}}},
      {"op":"finish","params":{"preset":"nacre","coat":0.5,"filmNm":565}}
    ],
    "project": true,
    "review": {
      "camera":{"width":768,"height":768,"yaw":0.55,"pitch":0.25,"distance":3,"lightYaw":0.8,"lightPitch":0.9},
      "variants":[{"label":"Raster"},{"label":"Ray tracing","renderer":"pathtrace","samples":8},{"label":"Normales","viewChannel":4}],
      "turntable":8
    },
    "unreal":{"materialOnly":true,"shareTextures":true,"mipBias":1,"colorCompression":"BC7"},
    "textures":{"unity-hdrp":{},"unity-urp":{},"gltf":{}},
    "gltf":{"unitToCm":100}
  }
]
```

- Les étapes de `steps` sont ordonnées. Les propriétés abrégées des anciens lots sont converties en étapes à la sauvegarde. Utilisez une seule des deux syntaxes par tâche. Les opérations disponibles sont `analyze`, `reproject`, `maps`, `mask`, `bake`, `layer`, `procedural`, `smart_material`, `ice`, `pom`, `finish`, `environment` et `camera`.
- Une étape `layer` contient `fill`, `projection` ou `reference`. Un `generator` facultatif peut référencer la clé d’un calque précédent. Les paramètres reprennent ceux de l’opération MCP associée. La graine commune est appliquée aux générateurs qui n’en fixent aucune.
- `reference` accepte aussi le fichier de photos calées de MeshShade (`meshshade.photo_views.v1`). Voir « Projeter des photos calées ».
- `validate` donne un minimum pour `coverage` et des maxima pour `missRate`, `overlaps`, `outsideTriangles` et `degenerateTriangles`. Le taux est compris entre 0 et 1. Les autres limites sont des nombres de texels ou de triangles. La validation concerne les étapes de diagnostic. Par défaut, `reproject` importe les cartes obtenues et échoue sans correspondance. Pour examiner une source partielle sans l’appliquer, utilisez `apply=false` dans les paramètres de cette étape de recette. Les contrôles et les seuils restent actifs. Pour examiner les images d’un résultat partiel, adaptez les seuils dans une copie de la recette.
- `textures` crée des jeux de textures pour Unity HDRP, Unity URP ou glTF. `gltf` produit le modèle, le binaire et les textures dans `Model`. La valeur de `unitToCm` est 100 pour un fichier en mètres, 1 pour un fichier en centimètres. Les extensions glTF de vernis, d’iridescence et d’anisotropie requièrent un lecteur compatible.
- Le projet garde l’atlas à sa résolution d’origine. `mipBias` et `maxSize` agissent à l’import Unreal. Les profils de compression, l’espace colorimétrique, le rôle et ces réglages font partie de la clé de mutualisation. Le manifeste décrit les éléments précalculés, dynamiques, ignorés et à vérifier sur un parent personnalisé.

### Projeter des photos calées

Une étape `layer` projette une ou plusieurs photos par la caméra exacte enregistrée dans le fichier. Trois écritures sont possibles pour `reference` :

```json
{"op":"layer","params":{"reference":"D:/Visage/photos.json"}}
{"op":"layer","params":{"reference":{"views":"D:/Visage/photos.json","view":"face"}}}
{"op":"layer","params":{"reference":[
  {"views":"D:/Visage/photos.json","view":"face","weight":3,"unitToCm":1,"meshUp":"z"},
  {"views":"D:/Visage/photos.json","view":"profil_G","weight":1,"mask":"D:/Visage/peau_profil.png"}
]}}
```

- Le fichier seul mélange toutes ses photos. Un objet avec `view` en projette une seule, comme `paint3d.project_reference`.
- Une liste mélange les photos nommées. Leurs couleurs sont accordées, la plus prioritaire (`weight`) sert de référence, et le résultat est un seul calque couleur, transparent là où aucune photo ne voit la surface. Le calcul est celui de `character.project_photos`. Il suit les UV du projet, y compris avec `autoUv` ou `atlas`.
- `mask` garde sa règle : le rouge permet la peinture. `keep` est blanc là où la peau est prise même de biais. `minFacing` règle l’inclinaison acceptée.
- `unitToCm` vaut 100 pour un modèle en mètres, 1 pour un modèle en centimètres. `meshUp` vaut `z` si le fichier du modèle a Z vers le haut. Ces deux réglages sont communs à la liste.
- `--resume` tient compte du contenu des photos, pas seulement du fichier qui les nomme.

### Laisser la carte graphique à Unreal

```powershell
python .\paint3d_batch.py D:\Lots\visages.json D:\Resultats\Visages --wait-gpu
```

Le lot attend que les autres programmes utilisent moins de 25 % de la carte graphique, et que 4096 Mio de mémoire vidéo soient libres. Il vérifie avant chaque tâche et entre les étapes. Une étape commencée va jusqu’au bout. Pendant une attente avant une tâche, son éditeur caché est fermé pour rendre la mémoire. Le temps d’attente ne compte pas dans `timeout`. Le journal indique la raison (`gpu-wait`), avec le nom du programme qui occupe la carte.

- `--gpu-below 40` change le seuil d’occupation, `--gpu-memory 8192` la mémoire demandée.
- `--gpu-timeout 30` abandonne la tâche après trente minutes d’attente. Relancez-la avec `--retry-failed`. Sans cette option, l’attente n’a pas de limite.
- `python .\gpu_state.py` affiche ce que le lot mesure. Les chiffres viennent des compteurs de Windows, pour toutes les marques de cartes.

Rejouez la recette dans un nouveau dossier. `--through 3` s’arrête après la troisième étape et produit les sorties demandées dans cet état. La numérotation commence à 1. Les étapes désactivées comptent dans la numérotation. Une valeur de 0 limite le travail au chargement du modèle et aux sorties.

```powershell
python .\paint3d_batch.py D:\Resultats\Essai01\Panneau01\recipe.json D:\Resultats\Essai02 --through 3
```

### Vérifier dans Unreal

Utilisez une copie de projet dédiée aux tests avec ShaderixelLink à jour, les outils de script de l’éditeur et Python activés. Le premier passage écrit dans `/Game/ShaderixelBatchQA` et `/Game/Shaderixel`. Le second relit les assets depuis le disque. Les contrôles portent sur les instances, le parent, les entrées PBR, les paramètres, les références aux textures partagées, le sRGB, la compression et les réglages de mip. La validation ne mesure ni la résidence GPU ni le rendu Nanite.

```powershell
$env:SX_BATCH = 'D:\Resultats\Essai01'
$script = (Resolve-Path .\verify_unreal.py).ProviderPath
foreach ($pass in '0','1') {
    $env:SX_VERIFY_REOPEN = $pass
    & $editor $project -run=pythonscript "-script=$script" -unattended -nop4 -NullRHI
    if ($LASTEXITCODE) { throw 'Échec de la validation Unreal' }
}
```

`$editor` désigne UnrealEditor-Cmd.exe et `$project` le fichier .uproject de test. Vérifiez le marqueur `SX_BATCH_PASS` et les deux rapports `unreal-imported.json` et `unreal-reopened.json`.

## Comparer deux variantes

L’étape `procedural` accepte les paramètres de `paint3d.procedural`. Dans une étape `layer`, utilisez `procedural` pour combiner une surface et un masque. `smart_material` ajoute une recette de la bibliothèque. Pour les masques de courbure, lancez la cuisson avant d’appliquer la pile. Un worker isolé voit la bibliothèque livrée et ses propres données.

```json
[
  {
    "id": "Panneau",
    "source": "D:/Etude/Panneau.fbx",
    "resolution": 1024,
    "steps": [
      {"op":"bake","params":{"kind":"smart_masks","size":1024}},
      {"op":"smart_material","params":{"name":"Acier de radoub"}},
      {"op":"layer","params":{"procedural":{"nodes":[{"id":"motif","effect":"sx_industrial","params":{"pattern":1}}]},"generator":{"type":"edge","amount":0.25}}},
      {"op":"finish","params":{"preset":"standard","selfShadow":0.9,"depthOffset":true}},
      {"op":"pom","params":{"enabled":true,"scale":0.015}}
    ],
    "review": {
      "camera":{"width":768,"height":768,"yaw":0.65,"pitch":0.25},
      "compare":true,
      "variants":[
        {"label":"Référence","studio":"grazing","supersample":3,"parallax":false},
        {"label":"Relief","studio":"grazing","supersample":3,"parallax":true}
      ]
    }
  }
]
```

Le mode `compare` utilise Pillow. Il compare chaque variante à la première, à dimensions égales, en RGB affiché sur 255. Le rapport JSON contient l’écart absolu moyen, la racine de l’erreur quadratique moyenne et la proportion de pixels différents. La planche HTML montre les écarts amplifiés quatre fois. Ces mesures permettent de repérer un changement de rendu. Elles ne constituent pas une note de qualité.
