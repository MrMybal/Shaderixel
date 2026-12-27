---
id: export
title: Export et livraison
description: Enregistrez d'abord le projet natif.
section: Livrer
order: 200
previous: tutorials
next: delivery
sourceRevision: 7a5600431c90406e
---

Enregistrez d'abord le projet natif. Une image de livraison stocke généralement le rendu ; le document natif conserve l'édition.

## Formats {#formats}

Fichier > Exporter propose l'export direct. Exporter sous offre format, transparence et variantes : PNG, JPEG, TIFF 16 bits, TGA et BMP.

PNG conserve l'alpha ; JPEG non, choisissez son fond. Les outils d'export PNG du graphe écrivent en 8 bits quelle que soit la précision du document.

Les exports PNG, JPEG et TIFF 16 bits conservent le profil colorimétrique incorporé au document. Pour vérifier le résultat, rouvrez le fichier dans une visionneuse qui gère les couleurs et comparez-le à l’original. Pour un traitement par lot, choisissez un dossier de sortie distinct et vérifiez un fichier avant de traiter toute la série.

Contrôlez dimensions, transparence, encodage et zone. Le zoom n'agit pas sur la taille exportée. Exporter sous peut produire des variantes de calques ou de régions selon ses réglages.

## Documents et variantes {#editable-files-and-variants}

Fichier propose PSD/PSB en calques, plans de travail et compositions. Gardez le projet natif : un autre éditeur ne reproduit pas nécessairement tous les effets.

Les outils de graphe exportent sur leur événement. Les chemins relatifs sont à côté du document enregistré ou dans exports/ à côté de l'application. Réutiliser le nom/préfixe remplace les fichiers.

## Moteurs et impression {#engines-and-print}

Activez sRGB pour l'albédo et désactivez-le pour les cartes numériques. Vérifiez normales OpenGL/DirectX et empaquetage. ORM = rouge occlusion, vert rugosité, bleu métallicité.

Un skin UI utilise tout le canevas sauf recadrage explicite. Prévoyez les ombres ou créez volontairement un cadre serré.

TIFF CMJN et épreuvage aident à l'impression. L'aperçu d'épreuve ne dispense pas de profils et réglages de destination corrects.

[Couleur et données](doc:color)
[Repères et plans de travail](doc:layout)
