---
id: troubleshooting
title: Dépannage, mises à jour et assistance
description: Résoudre un aperçu vide, un trait sans effet, une erreur de shader, un aperçu IA ou un échec de mise à jour.
section: Assistance
order: 400
sourceRevision: bc3b32297476b65e
---

Partez du symptôme visible, effectuez une vérification simple, puis contrôlez son résultat avant de modifier d’autres réglages. Enregistrez d’abord une copie modifiable. Le [diagnostic et les performances](doc:recovery) détaillent le parcours complet.

## Image vide ou contrôles absents {#blank-image-or-missing-controls}

| Symptôme | Vérification et correction | Signe de réussite |
| --- | --- | --- |
| Le canevas affiche un damier | Choisissez Image finale ; vérifiez visibilité, opacité, masque et écrêtage. Dans Graphe, reliez une image non vide à Output. | La composition attendue apparaît. |
| Une fonction s’ouvre sans image | Un .sxfn insère un nœud ; ouvrez plutôt le [projet d’entraînement](doc:tutorials) complet en .sxl. | Le projet contient une source reliée à Output. |
| Des paramètres ou ressources ont disparu | Effacez le filtre du panneau et affichez son onglet depuis Fenêtre. | Les contrôles de l’objet sélectionné réapparaissent. |

[Suivre le diagnostic d’un résultat vide](doc:recovery#empty-or-unexpected-image).

## Peinture et shaders {#painting-and-shader-problems}

Si un trait n’a aucun effet, vérifiez que la cible est déverrouillée et peignable, sélectionnez la vignette de l’image plutôt que son masque, retirez les sélections involontaires et vérifiez l’opacité du pinceau. Utilisez un nouveau calque de pixels ou convertissez le contenu procédural si nécessaire. La réussite est un trait visible sur la bonne cible ; annulez ce trait d’essai si vous ne souhaitez pas le conserver.

Pour une erreur de shader, ouvrez Édition > Erreurs de shaders et consultez shaderixel.log. Rétablissez l’effet ou la texture manquante et corrigez l’erreur de source/type signalée avant de comparer le rendu. Renommer un fichier shader ne répare pas les anciennes références. Vérifiez le halo pour les lectures voisines et la précision flottante pour les champs numériques. Consultez le [diagnostic des shaders et ressources](doc:recovery#shader-compilation-or-missing-resources).

## IA et mises à jour {#ai-and-updates}

Si l’IA montre encore l’entrée, vérifiez adresse du serveur, modèle installé et workflow API, puis lancez l’événement d’exécution et consultez son état. La réussite est un résultat conservé terminé ; un aperçu de l’entrée ne prouve pas la génération. Consultez la [configuration IA](doc:ai).

Aide > Rechercher des mises à jour utilise le moteur CyInstaller installé. Lisez l’erreur de connexion ou de vérification avant de réessayer. Annuler garde ouvert le travail non enregistré. Pour Inno Setup ou un ancien portable non géré, utilisez une nouvelle installation/extraction et une migration explicite des préférences. Un portable géré utilise son propre moteur. Un refus de politique de confiance sur une installation Ed25519/racine demande une installation neuve distincte ; ce n’est pas une erreur réseau. Consultez les [états de mise à jour et la migration](doc:settings#update-states).

## Assistance et aide hors ligne {#support-and-offline-help}

Conservez le dossier Documentation/ complet près de l’exécutable, avec Documentation.html et DocData/. Si le lecteur ou un média manque, réparez ou réinstallez le paquet. La lecture ne demande ni Internet, ni Node.js, ni serveur. Si la recherche semble vide, effacez ses filtres de contenu et de langage. Signets et notes dépendent de la politique de stockage local du navigateur.

Si le problème persiste, indiquez version de l’application, moteur D3D12/Vulkan, GPU/pilote, étapes exactes, résultat attendu/obtenu et projet minimal. Vérifiez les informations privées dans les journaux et captures avant partage. Utilisez le [dépôt Shaderixel](https://github.com/MrMybal/Shaderixel).

[Prise en main](doc:getting-started) · [Diagnostic et récupération détaillés](doc:recovery) · [Réglages](doc:settings)
