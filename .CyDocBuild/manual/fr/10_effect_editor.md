---
id: effect-editor
title: Graphe d'effet et éditeur de shader
description: L'Éditeur d'effets construit un effet avec des nœuds de calcul par pixel : mathématiques, échantillonnage, couleur et procédural.
section: Manuel
order: 9
parent: authoring
sourceRevision: cf055f1e4d44b361
---

[Créer shader, fusion et pinceau pas à pas](doc:shader-authoring)
[Toutes les opérations de shader intégrées](doc:builtin-nodes)

L'Éditeur d'effets construit un effet avec des nœuds de calcul par pixel : mathématiques, échantillonnage, couleur et procédural. Il produit du code shader. Le graphe principal assemble des effets et images complets.

```image
{"id": "effect-graph", "src": "assets/manual/effect_graph_fr.png", "alt": "Éditeur visuel d’effet : calculs reliés et aperçu direct.", "controls": "minimal"}
```

## Modifier un effet {#modify-an-effect}

Sélectionnez l'effet puis Modifier une copie (graphe) lorsqu'un graphe éditable existe. Les effets livrés sont protégés ; la copie conserve l'original.

Reliez le calcul à la sortie d'effet, exposez des paramètres avec unités et valeurs initiales utiles, puis examinez aperçu et compilation. Une entrée manquante ou une erreur peut empêcher le résultat.

L'édition HLSL/Slang est également disponible. Ctrl+Entrée compile dans l'éditeur de code approprié. Fichier > Importer un effet HLSL accepte le code annoté.

## Familles d'effets {#effect-kinds}

- Filtre : lit et traite une image.
- Draw / générateur : crée du contenu sans entrée image.
- Fusion : combine fond, calque et masque.

Le nom du fichier .slang est l'identifiant stable. Le renommer peut casser les références même si le libellé affiché reste identique.

## Échantillonnage et export {#sampling-and-export}

Toute lecture de voisins doit déclarer un halo fixe, dépendant d'un paramètre ou couvrant toute l'image. Sans cela, le rendu par tuiles peut différer de l'aperçu.

Employez la bonne convention alpha et inspectez les bords transparents à pleine échelle.

Dans **Exporter vers un matériau Unreal**, choisissez **Translucide non éclairé** pour conserver la couleur émissive et l’opacité, ou **PBR opaque · Couleur de base** pour éclairer le RGB du graphe sans utiliser son alpha.

**PBR opaque · Revêtement** attend trois masques en sortie du graphe. Le rouge commande l’usure, le vert le dépôt et le bleu le grain. Si l’effet suivant lit cette sortie sur sa première entrée et expose les couleurs Paint, Alloy et Oxide, sélectionnez-le pour transférer sa palette. Seules les trois valeurs sont reprises. Dans Unreal, VertexWear à 1 limite l’usure au rouge des sommets. À 0, les couleurs des sommets sont ignorées.

Indiquez les chemins des textures déjà importées dans Unreal, par exemple `/Game/Textures/T_Patina`. Les entrées du revêtement utilisent des masques linéaires en compression Masks avec Wrap sur les deux axes. DetailNormal attend une normale tangentielle DirectX en compression Normalmap. Un champ vide utilise une texture du moteur. Le script ne copie aucun pixel du document.

Exécutez le fichier Python dans Unreal Editor avec les extensions Python Editor Script et Editor Scripting Utilities actives. En PBR, gardez le même parent et changez le nom de l’instance pour créer une variante. **Transférer uniquement les valeurs** permet d’utiliser un parent opaque Default Lit existant avec les mêmes noms et types de paramètres. Seule l’instance indiquée reçoit les réglages du graphe et la palette choisie. Après une modification du câblage ou des textures du parent, choisissez de nouveaux noms de parent et d’instance.

[Créer des presets](doc:authoring)
[Couleur et données](doc:color)
