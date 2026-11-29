---
id: libraries
title: Choisir une bibliothèque
description: Recherchez une famille dans la Bibliothèque de nœuds.
section: Manuel
order: 10
parent: image-graph
sourceRevision: 63bfd6d7834b1ba0
---

Recherchez une famille dans la Bibliothèque de nœuds. La référence Effets décrit les métadonnées et valeurs initiales des shaders livrés. Fonctions décrit les .sxfn, broches, variables exposées et événements. Ces références sont générées depuis les fichiers distribués.

## Photo, composition et graphisme {#photo-compositing-and-graphic-work}

Photo Essentials regroupe développement, contraste local, virage, grain et vignette. Masks fournit détourage colorimétrique, sélection de luminance, nettoyage de matte et extraction alpha. Strength et les masques limitent la correction.

Graph Layers crée des fonds et panneaux procéduraux ; Graph Effects assemble des réglages. Les .sxfn appartiennent au graphe principal ; les shaders sous-jacents peuvent avoir leurs propres graphes d'effet.

Game Art offre grille de pixels, palettes, contours, états de sprite et contrôle de transparence. Prévoyez du vide pour contours et ombres. Les autres familles couvrent matières, styles, impression/scan et logos.

## Textures et interfaces {#texture-and-ui-work}

PBR et Textures couvrent nettoyage, estimations de cartes, normales, empaquetage, raccords et export. ComfyUI exige un serveur avec les modèles et workflows nécessaires.

UI UV couvre coordonnées, découpes, atlas, répétition et échantillonnage. UI Toolkit ajoute formes SDF, bordures, flux/parallaxe, transitions, motifs et états.

## Direct ou exécuté {#live-versus-executed}

Un sous-graphe direct suit ses entrées. Un outil d'export ou d'IA agit sur un événement explicite. Un résultat conservé ne change qu'après réexécution ou effacement. Les presets utilisateur ne rejoignent pas automatiquement la référence embarquée.

[PBR](doc:pbr)
[Textures UI](doc:ui-textures)
[IA et agrandissement](doc:ai)


Dans la référence d’une fonction, le graphe interactif montre les connexions enregistrées sans les exécuter. Ouvrez **Vue textuelle : nœuds et connexions** pour rechercher noms, rôles et ports ; choisissez **Afficher** pour centrer un nœud. **Explorer le graphe** active déplacement, zoom à la molette et navigation clavier ; Échap revient à la lecture. En mode lecture, la molette fait défiler le manuel.
