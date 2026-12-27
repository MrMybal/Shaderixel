# Shaderixel — notes de version

[English](VERSION.md) · [Français](VERSION.fr.md) · [README](README.fr.md)

## 0.3.0 · Matières à l’échelle réelle et corrections de l’éditeur

- Composez un mur, une toiture ou un pavage avec 15 nouveaux nœuds et sept recettes de matières. Réglez la taille du motif en centimètres et la profondeur du relief en millimètres. La couleur, la hauteur et la rugosité peuvent chacune avoir leur propre source.
- Lancez `surface.generate` pour écrire les cartes, une hauteur en 16 bits et une recette `.surface.json` réutilisable. Sous Windows, utilisez `ShaderixelCli --headless list all` ou le [module Python](sdk/python/shaderixel.py) avec un GPU compatible. Sous Linux, le mode sans fenêtre reste limité aux opérations sur les personnages.
- Choisissez le jeu d’UV à peindre à l’import. Utilisez glTF pour transmettre des masques en couleurs de sommets. Le paquet Unreal inclut la hauteur même si la parallaxe est désactivée.
- Les UV automatiques de la sphère par défaut, les longues piles de calques et la fusion vers le bas avec écrêtage ou opacité réduite ont été corrigés. Les photos suivent leur orientation EXIF. Les exports PNG, JPEG et TIFF conservent le profil colorimétrique du document.
- **Gardez une copie modifiable avant de transformer toute l’image.** Une rotation, un étirement ou une symétrie peut alors convertir le texte en pixels. Les marges de cuisson s’arrêtent désormais aux triangles voisins, ce qui peut légèrement modifier les bords après un nouveau calcul.

[Téléchargements et empreintes SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.3.0)

## 0.2.0 · Texte sur l’image et peau de personnage à partir de photos

- Choisissez **Texte** (T) et cliquez dans l’image pour écrire ou modifier un calque de texte. Un double-clic sélectionne un mot et un triple clic sélectionne une ligne.
- La commande `ShaderixelCli --headless list` présente les 12 opérations de personnages. Huit nouveaux outils sont accessibles via MCP et le CLI. Commencez par `character.project_photos`, puis corrigez l’éclairage, complétez les zones cachées, produisez les cartes et nettoyez les paupières et les lèvres. Assemblez des régions avec `character.blend_zones` et comparez le résultat aux photos avec `character.review`.
- Pour traiter les photos UV hors ligne, passez `ai=false` à `character.delight_photo_uv`. Le traitement par IA demande toujours un modèle ComfyUI local.
- Pondérez plusieurs vues dans un même calque Paint 3D. Les projets acceptent jusqu’à 8192 pixels par côté. Les outils de peau hors ligne traitent les textures rectangulaires jusqu’à 16384 pixels par côté.
- `character.update_unreal_textures` prépare un script pour mettre à jour les textures existantes dans Unreal. Vérifiez les noms des ressources avant de l’exécuter et conservez une copie de votre travail.

[Téléchargements et empreintes SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.2.0)

## 0.1.0-alpha.20261222 · Essai sur pièces, textures de personnages et récupération

- Dans Paint 3D, **Essai sur pièces** compare un matériau sur huit modèles au maximum, avec leurs UV et leur échelle. Vérifiez la taille d’une répétition et la densité de texels avant l’export.
- Inspectez les modèles texturés avec `paint3d.check_source`. La reprojection tient compte des UV répétées, des facteurs de matériau glTF, de l’échelle et du décalage des textures. Pour remplacer une carte liée en conservant les calques et leurs corrections, utilisez `replace=true`.
- Générez la peau et les iris sur quatre tuiles UDIM canoniques. La commande `ShaderixelCli --headless list` présente les outils de personnages, dont l’export des cartes de rides pour Unreal. Le traitement des photos UV demande une instance locale de ComfyUI et un modèle compatible.
- Après un arrêt brutal, choisissez **Récupérer**, vérifiez chaque document et enregistrez-le sous un nouveau nom. Le réglage **Affichage → Sauvegarde automatique** est fixé à cinq minutes par défaut.
- **Gardez une copie de vos projets importants avant de les enregistrer.** Les projets avec cartes intégrées ou couleurs de sommets peuvent passer au format v4, illisible par les anciennes versions. Pour reprendre un lot et réutiliser les résultats complets et inchangés, ajoutez `--resume`.

[Téléchargements et empreintes SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261222)

## 0.1.0-alpha.20261216 · Atelier de surfaces et reconnaissance des pièces

- L’atelier Paint 3D identifie les composants et propose des matériaux, de l’usure fonctionnelle, des marquages et des trappes en relief. Les réseaux ramifiés, les fibres, les colonies et les excroissances complètent les outils organiques.
- Un profil partagé permet de coordonner la palette et l’échelle des détails sur plusieurs meshes. Le contrôle qualité signale notamment les coutures, les répétitions et les problèmes de décalques.
- La reconnaissance hybride est facultative et désactivée par défaut. Avec Ollama et Qwen3-VL en local, Shaderixel recadre les petites pièces, regroupe les copies et confronte les propositions aux formes, noms et matériaux. Vérifiez les rôles avant de les appliquer. Aucun poids de modèle n’est inclus.
- Le MCP et les SDK donnent accès à l’atelier, aux contrôles de glace et aux scripts de traitement par lot. Les projets existants et la reconnaissance native restent utilisables sans Ollama.
- Les masques de relief et de peau, la reprojection et les transferts de matériaux évoluent. Pour utiliser les nouveaux paramètres Unreal, recompilez ShaderixelLink à partir des sources livrées.

## 0.1.0-alpha.20261215 · Matériaux procéduraux et rendu de studio

- Paint 3D propose deux matériaux intelligents, Acier de radoub et Cuivre de toiture. Réglez la largeur de l’usure en centimètres, sélectionnez des pièces, des matériaux ou des couleurs de sommet et tenez compte des obstacles pour les dépôts.
- Les sept nouveaux nœuds procéduraux produisent des motifs industriels, du bruit, des champs de distance, des îlots et des déformations. Une hauteur peut alimenter six cartes PBR modifiables dans le projet.
- Le POM des matériaux et décalques gagne un auto-ombrage adaptatif et une écriture dans le tampon de profondeur. Les aperçus raster acceptent jusqu’à 4 × 4 échantillons par pixel.
- Le path tracing utilise les calques peints et prend en charge les finitions, la réfraction, l’absorption dans les volumes fermés et une approximation de la diffusion. Le POM, les décalques et l’anisotropie restent propres au raster.
- Les agents peuvent importer les cartes d’un GLB, contrôler les UV, reprojeter des textures, gérer les graphes et les masques ou comparer des rendus sous quatre éclairages. Le SDK inclut des recettes par lot pour Windows et des exemples de vérification Unreal.
- Les exports glTF et les jeux de textures pour Unity complètent le transfert Unreal. Pour les nouveaux parents de matériaux, recompilez ShaderixelLink à partir des sources livrées et réexportez les matériaux concernés.

## 0.1.0-alpha.20261214 · Export Unreal et contrôle du relief

- L’export Unreal accepte les dossiers vides et peut créer une révision voisine sans écraser un export existant. Le mode matériau seul évite de dupliquer la géométrie.
- Pour les UV répétées, Paint 3D peut conserver les coordonnées du fichier. ShaderixelLink utilise un parent POM adapté et importe les maillages avec relief en pleine précision UV.
- `paint3d.preview` compare le rendu avec et sans parallaxe à caméra et exposition fixes. Les normales et les réglages de la vue interactive sont conservés.
- `api.status` vérifie que l’éditeur répond avant un traitement par lot. Le catalogue distingue les opérations, les alias et les entrées de l’interface.
- Sous Windows, ShaderixelLink privilégie l’installation CyInstaller vérifiée. Les tests isolés ne remplacent plus son chemin.
- Pour utiliser le nouveau parent POM, mettez à jour les sources de ShaderixelLink dans votre projet Unreal, recompilez le plugin et réexportez les matériaux à UV répétées.

[Publication et empreintes SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261214)

## 0.1.0-alpha.20261213 · Décalques, relief et API commune

- Paint 3D permet de placer et de modifier des décalques projetés ou adaptés au maillage. Les projets conservent leurs réglages. L’échange avec MeshShade et les exports glTF et OBJ sont inclus.
- Le POM des matériaux et décalques filtre les hauteurs et adapte le nombre d’échantillons au détail visible. Un nœud HLSL autonome assure le rendu dans Unreal.
- L’export Unreal crée des matériaux PBR opaques, des parents partagés et des instances paramétrables. Les sources de ShaderixelLink sont incluses.
- L’Explorateur API permet de découvrir, valider et lancer les opérations accessibles depuis le MCP, le CLI et les SDK.
- Conservez une copie des projets avant de les enregistrer avec des décalques. Les lecteurs glTF classiques affichent les textures PBR sans parallaxe dynamique.

[Version et empreintes SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261213)

## 0.1.0-alpha.20261205 · Orchestration embarquée de l’assistant

- CyMCPSDK 0.8.0, Code Mode embarqué et documentation à la demande activés par défaut.
- Recherche par catégorie, chargement des schémas utiles et grep paginé des résultats conservés sans réexécution.
- Noms `shaderixel.*`, profils d’accès et choix explicites des utilisateurs préservés.
- Paquets Windows et Linux natifs recompilés localement, avec manuel hors ligne et mécanisme CyInstaller de mise à jour et de retour arrière.

[Release](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261205)


## 0.1.0-alpha.20261128 · Alpha Windows et Linux natif

- Moteur CyInstaller 0.1.0 publié ; mode GitHub explicite avec HTTPS et SHA-256, sans signature Ed25519 ni clé de signature.
- Setup hors ligne et ZIP portable géré Windows x64 ; `.run`, `.deb` et ZIP portable géré Linux x64, avec dépendances, exemples et documentation hors ligne complets.
- Chaque copie portable possède son updater et ses dossiers UserData relatifs, même après déplacement. Les installations Debian gardent les données XDG habituelles par utilisateur.
- Manuel bilingue CyDoc 0.2.0, parcours pratiques, schémas accessibles et vue textuelle des graphes avec recherche.
- Catalogue partagé CyModelHub et intégration MCP/CLI actuelle.
- Les anciennes copies non gérées demandent une nouvelle installation/extraction et une migration explicite des préférences. Une mise à jour ordinaire ne peut pas rétrograder une confiance Ed25519/racine existante.

[Release et fichiers SHA-256](https://github.com/MrMybal/Shaderixel/releases/tag/v0.1.0-alpha.20261128)


## 0.1.0-alpha.20261126 · Intégration locale

- CyInstaller 0.1.0 : mises à jour signées, confirmation du démarrage et retour arrière.
- Adaptateur unique, setup hors ligne et migration conservant préférences et données.
- CyMCPSDK 0.7.5, révision `35d2d4f`, découverte MCP et profils préservés.

## 0.1.0-alpha.20261120 · Alpha

Installeur et ZIP portable Windows x64 avec D3D12, Vulkan et `ShaderixelCli.exe`.

- Mise à jour vers CyMCPSDK 0.7.2, commit `e562c73`.
- Free devient le profil par défaut pour les configurations sans choix enregistré. Quand le serveur MCP est activé, l’adresse locale suffit pour appeler toutes les opérations exposées. La validation des arguments reste active.
- Local contrôlé applique les autorisations de Shaderixel. Jeton seul exige un jeton Bearer. Protégé combine les deux contrôles. Les profils déjà choisis sont conservés.
- Le README, le guide de l’assistant et le manuel hors ligne décrivent les profils et la connexion des clients MCP et du CLI.

[Historique des sources](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261120)

## 0.1.0-alpha.20261119.1 · Alpha

Installeur et ZIP portable Windows x64 avec D3D12, Vulkan et `ShaderixelCli.exe`.

- L’assistant intégré, le CLI et le serveur MCP local partagent le registre d’opérations de CyMCPSDK 0.7.0.
- Le pilotage de Paint 3D couvre les projets, les canaux de matière, la caméra, les traits, les scripts et le rejeu des particules, la cuisson et l’export des textures PBR.
- L’assistant peut lire les contrôles visibles, capturer la fenêtre principale de Shaderixel, parcourir les menus et envoyer des entrées dans cette fenêtre. Les modifications et l’accès aux fichiers ont chacun leur autorisation.
- La portée du rayon d’émission des particules est corrigée en vue orthographique.
- Le manuel hors ligne et le guide de l’assistant décrivent la configuration, les permissions et des exemples CLI.

[Historique des sources](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261119.1)

## 0.1.0-alpha.20261119 · Alpha

Installeur et ZIP portable pour Windows x64, avec les exécutables D3D12 et Vulkan.

- Le Paint 3D ajoute des outils de peinture et de retouche de surface, et améliore la gestion des UDIM et l’export des textures.
- Les nouvelles brosses à particules couvrent la rouille, la boue, la pluie et la poussière. L’onglet Simulation permet de modifier les scripts d’émission, d’évolution et d’impact et de rejouer le dernier geste.
- Les scripts peuvent définir des réglages, des groupes conditionnels et des valeurs par défaut. Gouttes vagabondes illustre les modes d’impact, la force du rebond et la réinitialisation des groupes.
- Les boutons Windows de réduction, d’agrandissement et de fermeture sont intégrés à la barre de menus de Shaderixel.

## 0.1.0-alpha.20261106 · Alpha

Publiée le **2026-11-06** pour **Windows x64**. Cette version expérimentale est
destinée aux essais et aux retours.

[Historique des sources](https://github.com/MrMybal/Shaderixel/tree/v0.1.0-alpha.20261106)

### Changements de cette alpha

La publication du 2026-11-06 met à jour la documentation CyDoc embarquée et en ligne :

- Éditions anglaise/française complètes, avec identifiants de pages et sections communs.
- Navigation par tâches, recherche en haut de page, thèmes et lecture mémorisée.
- Illustrations locales, galeries et graphes de fonctions interactifs.
- Signatures, paramètres et exemples des API publiques C/Python.
- F1 contextuel et aide des outils, pinceaux, commandes et nœuds sélectionnés.
- Projets guidés, compatibilité des anciens liens et lecteur hors ligne complet.

Les améliorations des alphas précédentes restent incluses : saisie numérique,
dimensions fractionnaires en pixels ou pourcentage, conversion en calques de
pixels modifiables, bibliothèques UI UV/UI Toolkit et mises à jour GitHub avec
vérification de l’installeur. Elles précèdent cette mise à jour documentaire.
Le README et la vitrine peuvent évoluer indépendamment de l’installeur publié ;
une modification de présentation ne crée pas une nouvelle version binaire.

### Problèmes connus et limites documentées

Les notes publiées ne fournissent pas de liste détaillée de bogues. Consultez le
[suivi des problèmes](https://github.com/MrMybal/Shaderixel/issues) pour les défauts
signalés. Les contraintes documentées ci-dessous ne forment pas une liste exhaustive :

- **Plateformes** : Windows x64, à partir de Windows 10 version 2004. D3D12 et
  Vulkan demandent chacun un GPU et un pilote compatibles. Aucun paquet Linux
  ou macOS n’est publié.
- **Projets alpha** : fonctions et formats natifs peuvent évoluer. Conservez
  les originaux modifiables et des exports de livraison séparés.
- **Développement photo** : les formats d’appareil pris en charge dépendent du
  décodeur disponible. Les profils XML d’objectifs sont externes et non livrés.
  Les cartes photo-vers-PBR estiment les propriétés de surface depuis une image.
- **IA** : ComfyUI demande un serveur actif, des modèles installés et des workflows
  API compatibles. Les presets spécialisés de profondeur/PBR exigent un workflow
  fourni ; ils n’installent ni modèles, ni nœuds supplémentaires.
- **Données UV/SDF** : utilisez un document flottant 32 bits et la bonne
  interprétation des données. Les états de texture UI sont des valeurs explicites ;
  les événements des widgets restent gérés par l’interface hôte.
- **Animation** : les images partagent le contenu des calques. Les poses peintes
  distinctes demandent des calques séparés ou des objets dynamiques indépendants.
  La vidéo est échantillonnée à 30 images/s ; le GIF impose aussi ses contraintes
  de durée et de couleur.
- **Unreal Engine** : les sources du connecteur doivent être compilées pour
  l’éditeur cible. Aucun plugin précompilé par version de moteur n’est inclus.
- **Aide hors ligne** : conservez `Documentation.html` et le répertoire `DocData/`
  complet ensemble, dans le dossier `Documentation/` de l’application.

Consultez [le dépannage](https://mrmybal.github.io/Shaderixel/Documentation.html#/fr/troubleshooting),
[la configuration IA](https://mrmybal.github.io/Shaderixel/Documentation.html#/fr/ai),
[l’animation](https://mrmybal.github.io/Shaderixel/Documentation.html#/fr/animation)
et [l’intégration Unreal](https://mrmybal.github.io/Shaderixel/Documentation.html#/fr/unreal-link).

### Mettre à jour et signaler un problème

Utilisez **Aide > Rechercher des mises à jour...** en incluant les versions alpha.
La recherche au démarrage suit la préférence enregistrée ; téléchargement et
installation restent des actions explicites. Le premier installeur du 2026-11-03
demande une première mise à niveau manuelle pour activer les mises à jour.

Signalez les problèmes dans le [suivi de Shaderixel](https://github.com/MrMybal/Shaderixel/issues)
en précisant version, moteur D3D12/Vulkan, GPU/pilote, étapes de reproduction et,
si possible, un projet minimal. Vérifiez les fichiers et journaux avant de les joindre.
