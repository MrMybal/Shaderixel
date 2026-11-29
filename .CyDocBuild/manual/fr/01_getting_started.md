---
id: getting-started
title: Prise en main
description: Découvrir les éditeurs, créer une première image et choisir un parcours pratique.
section: Bien démarrer
order: 0
previous:
next: workspace
sourceRevision: 8a4bb6c95387d8ea
---

Shaderixel est un éditeur d’images sur GPU pour peindre, composer et créer des textures. Commencez avec des calques modifiables, reliez des opérations sur des images complètes dans le graphe principal ou construisez le calcul par pixel d’un effet dans l’éditeur d’effets distinct. Paint 3D prolonge ce travail vers les matériaux sur un maillage.

```image
{"id":"layers-view","src":"assets/manual/layers_view_fr.png","alt":"Travail en calques : canevas, graphe généré et propriétés modifiables.","controls":"minimal"}
```

Commencez par l’exercice de cinq minutes ci-dessous, puis utilisez **Suivant** pour découvrir espace de travail, documents, calques, peinture, projets guidés et livraison. L’arbre de navigation reste disponible pour consulter directement une référence.

**Utiliser ce manuel.** Aide > Documentation et F1 ouvrent le manuel local complet. F1 tient compte de l’éditeur actif, de l’outil ou de l’effet sélectionné ; Propriétés > Aide sur la sélection et le menu contextuel d’un nœud proposent la même référence. Aide > Documentation rouvre la dernière page demandée depuis l’application. Une fonction inconnue renvoie aux bibliothèques ; un effet personnalisé renvoie à la création d’effets.

La recherche en haut trouve les pages et les sections correspondantes ; Ctrl+K ouvre le dialogue de recherche. Filtrez par type de contenu ou langage de code, puis effacez les filtres pour élargir la recherche. L’anglais et le français partagent les mêmes adresses de pages et de sections. Le mode lecture masque la navigation ; Mon espace conserve signets et notes si le stockage local est disponible. Le zoom du navigateur règle la taille du texte. Images et schémas s’agrandissent dans la fenêtre ; Échap ferme l’agrandissement.

## Installer et démarrer {#install-and-launch}

Utilisez l’installateur Windows x64 ou extrayez le ZIP portable complet dans un dossier accessible en écriture. Shaderixel.exe exige Windows 10 version 2004 ou ultérieure et un GPU D3D12 ; ShaderixelVk.exe utilise un pilote Vulkan compatible. L’installation par utilisateur contient les bibliothèques nécessaires et n’exige pas de droits administrateur. Elle propose %LOCALAPPDATA%/Programs/Shaderixel sous Windows ou $HOME/.local/opt/Shaderixel pour un .run Linux ; vous pouvez choisir un autre dossier accessible en écriture. Une installation gérée conserve son chemin enregistré. Pour le changer, sauvegardez les fichiers personnels hors du programme, désinstallez en conservant configuration/données, puis réinstallez dans une destination vide. Ne renommez pas un dossier installé et ne modifiez pas son reçu. Le .deb natif garde /opt/mrmybal.shaderixel. Les paquets Linux x64 natifs comprennent un .run hors ligne, un .deb Debian/Ubuntu et un ZIP portable géré, pour Ubuntu 24.04 ou un système compatible avec pilote Vulkan.

Aide > Rechercher des mises à jour utilise le moteur CyInstaller installé pour la recherche, la vérification, l’installation et le retour arrière. Les copies portables gérées conservent updater et dossiers UserData localement et se mettent à jour directement. Pour migrer depuis Inno Setup ou un ancien portable non géré, sauvegardez d’abord les données personnelles. Si la destination voulue est occupée, utilisez l’ancien désinstalleur vérifié et confirmez que la cible est disponible avant le nouveau setup. Une première extraction portable utilise un dossier vide distinct et un import explicite des préférences. Le mode GitHub vérifie les téléchargements HTTPS et les SHA-256 ; cette distribution n’utilise pas de signature Ed25519. Gardez vos projets modifiables et leurs ressources liées séparément de l’application installée.

## Une première image en cinq minutes {#first-image-in-five-minutes}

Prérequis : Shaderixel est ouvert, un dossier de projet est accessible en écriture et le mode Calques est sélectionné. Aucun service IA, téléchargement de ressource ni connaissance des graphes n’est nécessaire.

```steps
{"items": [{"title": "Créer un canevas", "body": "Choisissez Fichier > Nouveau, réglez largeur, hauteur et précision, puis le mode Calques. Vous pouvez aussi ouvrir une image avec Ctrl+O.", "result": "Un onglet de document et son canevas apparaissent.", "troubleshooting": "Si le canevas est caché, rétablissez son panneau depuis Fenêtre ; consultez l’[espace de travail](doc:workspace)."}, {"title": "Peindre un trait visible", "body": "Sélectionnez un calque de pixels, choisissez Pinceau (B), une couleur de premier plan, puis peignez.", "result": "Le trait apparaît sur ce calque.", "troubleshooting": "Vérifiez verrou, visibilité, opacité et vignette de l’image. Retirez une sélection involontaire ; consultez la [peinture](doc:painting)."}, {"title": "Garder un effet modifiable", "body": "Ajoutez un effet comme filtre de calque. Modifiez un paramètre dans Propriétés, puis désactivez et réactivez le filtre pour comparer.", "result": "L’apparence change et le calque peint d’origine reste disponible.", "troubleshooting": "Sélectionnez le calque et le filtre voulus ; consultez les [calques](doc:layers)."}, {"title": "Masquer une partie du calque", "body": "Ajoutez un masque de calque et peignez en noir sur sa vignette. Sélectionnez de nouveau la vignette de l’image pour peindre en couleur.", "result": "La zone masquée disparaît sans effacer le contenu du calque.", "troubleshooting": "Si tout le calque disparaît, vérifiez remplissage et opacité du masque ; consultez les [masques](doc:masks)."}, {"title": "Enregistrer le projet et exporter une image", "body": "Appuyez sur Ctrl+S pour enregistrer un document natif .sxl. Utilisez Fichier > Exporter ou Exporter sous pour écrire un PNG dans le dossier choisi.", "result": "Vous disposez d’un projet modifiable et d’une image séparée qui se rouvre avec les dimensions et l’alpha attendus.", "troubleshooting": "Un export n’enregistre pas le projet natif. Si le PNG diffère, vérifiez la [livraison](doc:delivery) avant de le remplacer."}]}
```

Le damier représente la transparence. Le projet natif .sxl conserve le travail modifiable ; le PNG est une image de livraison. Exporter ne remplace pas l’enregistrement du projet modifiable.

## Choisir son point de départ {#choose-a-starting-point}

| Votre objectif | Commencer ici | Poursuivre avec |
| --- | --- | --- |
| Peindre ou composer une image | [Calques](doc:layers) et [peinture](doc:painting) | [Convertir un fond et peindre](doc:tutorials#2-turn-a-procedural-layer-into-paintable-pixels) |
| Corriger une photo | [Parcours photo](doc:photo) | [Variantes d’exposition](doc:tutorials#6-develop-an-image-and-export-exposure-alternatives) |
| Créer une matière depuis une photo | [Cartes PBR](doc:pbr) | [Inspecter les cartes avant export](doc:tutorials#3-inspect-photo-derived-pbr-maps-before-export) |
| Redimensionner une interface | [Textures d’interface](doc:ui-textures), en précision 32 bits flottants | [Exercice nine-slice](doc:tutorials#1-resize-an-interface-skin-without-stretching-its-corners) |
| Peindre un modèle | [Paint 3D](doc:paint3d) | [UV et cuisson des cartes du maillage](doc:uv-baker) |
| Assembler des traitements | [Graphe image principal](doc:image-graph) | [Fonctions et exécution](doc:automation) |

## Trouver une procédure complète {#find-a-complete-procedure-or-reference}

Les [projets guidés](doc:tutorials) proposent sept exercices et six fichiers d’entraînement modifiables. L’[espace de travail](doc:workspace) présente les éditeurs. La référence couvre les effets/fonctions livrés, outils, pinceaux, commandes enregistrées et nœuds intégrés ; les presets ajoutés par l’utilisateur peuvent différer.

- [Nœuds intégrés](doc:builtin-nodes) : distinguer données image, shaders par pixel et exécution explicite.
- [Panneaux et dialogues](doc:panels) : trouver un contrôle ou rétablir un panneau.
- [Réglages et mises à jour](doc:settings) : langue, tablette, historique et installation.
- [Livraison des assets](doc:delivery) : dimensions, canaux, précision et applications destinataires.
- [Dépannage](doc:troubleshooting) et [diagnostic et récupération](doc:recovery) : partir du symptôme visible.
