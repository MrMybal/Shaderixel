# Traitement Paint 3D par lot sous Windows

Le script `paint3d_batch.py` utilise Python 3 et sa bibliothèque standard. Il lit les reçus CyInstaller, vérifie la capacité `paint3dBatch` du CLI et lance le Shaderixel installé dans un processus masqué avec un profil temporaire. Chaque appel cible son PID. L’éditeur interactif et ses documents restent indépendants. Les traitements GPU nécessitent une session graphique.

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

Le script ne remplace aucun répertoire de résultat existant. Il renvoie le code 1 si une tâche a échoué. Les lectures qui attendent la préparation des shaders sont relancées dans le délai de la tâche. Une écriture dont le résultat est incertain n’est jamais rejouée automatiquement.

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
- `validate` donne un minimum pour `coverage` et des maxima pour `missRate`, `overlaps`, `outsideTriangles` et `degenerateTriangles`. Le taux est compris entre 0 et 1. Les autres limites sont des nombres de texels ou de triangles. La validation concerne les étapes de diagnostic. Par défaut, `reproject` importe les cartes obtenues et échoue sans correspondance. Pour examiner une source partielle sans l’appliquer, utilisez `apply=false` dans les paramètres de cette étape de recette. Les contrôles et les seuils restent actifs. Pour examiner les images d’un résultat partiel, adaptez les seuils dans une copie de la recette.
- `textures` crée des jeux de textures pour Unity HDRP, Unity URP ou glTF. `gltf` produit le modèle, le binaire et les textures dans `Model`. La valeur de `unitToCm` est 100 pour un fichier en mètres, 1 pour un fichier en centimètres. Les extensions glTF de vernis, d’iridescence et d’anisotropie requièrent un lecteur compatible.
- Le projet garde l’atlas à sa résolution d’origine. `mipBias` et `maxSize` agissent à l’import Unreal. Les profils de compression, l’espace colorimétrique, le rôle et ces réglages font partie de la clé de mutualisation. Le manifeste décrit les éléments précalculés, dynamiques, ignorés et à vérifier sur un parent personnalisé.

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
