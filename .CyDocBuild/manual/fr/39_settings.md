---
id: settings
title: Réglages, espaces de travail et mises à jour
description: Shaderixel distingue réglages du document, préférences de l’application et ressources de bibliothèque.
section: Manuel
order: 38
parent: workspace
sourceRevision: cfdb93054b9a71d3
---

Shaderixel distingue réglages du document, préférences de l’application et ressources de bibliothèque. Enregistrer un projet ne copie pas toutes les préférences ni ses ressources externes.

## Interface et lecture {#interface-and-reading}

Affichage > Langue choisit la langue de l’interface ; une configuration neuve utilise l’anglais. Affichage > Thème choisit palette et densité confortable/compacte. Les liens d’aide utilisent la langue de l’interface. Le sélecteur CyDoc peut choisir anglais/français indépendamment ; le zoom du navigateur modifie la lecture sans changer l’échelle de l’éditeur. Positions de lecture et favoris utilisent le stockage local lorsqu’il est disponible.

Fenêtre contrôle les panneaux et espaces enregistrés. Ouvrez Peinture pour les pinceaux, 3D pour matériaux/rendu et IA pour les fournisseurs. Un panneau ouvert peut être caché derrière un onglet. Rétablissez l’onglet ou l’espace avant de le croire fermé. Un filtre de panneau peut aussi cacher les réglages jusqu’à son effacement.

## Mémoire de l’historique {#history-memory}

Les réglages de mémoire ont trois budgets : retouches récentes sur GPU pour annulation rapide, maximum d’historique GPU et anciennes retouches compressées en RAM. Auto les déduit du matériel. Désactivez Auto sur une ligne pour saisir un budget manuel ; les limites affichées en Go sont enregistrées avec les préférences.

Réduire les budgets peut supprimer d’anciennes étapes d’annulation. Ce n’est pas une sauvegarde sur disque. Gardez des versions natives avant les grandes modifications et ne consacrez pas toute la VRAM à l’historique : surfaces, calculs intermédiaires, pinceaux et rendus en ont aussi besoin.

## Tablette et valeurs numériques {#tablet-and-numeric-controls}

Les réglages tablette choisissent Windows Ink ou Wintab et la courbe de pression. Si Wintab ne s’initialise pas, Shaderixel utilise Windows Ink. Testez avec le périphérique réel ; un shader peut ignorer les canaux fournis. Les flottants modifiables acceptent point et virgule. Les entiers restent entiers et les contrôles désactivés ne se modifient pas.

## IA et pont local {#ai-and-local-bridge}

Dans Assistant IA, choisissez le fournisseur et le modèle du chat. Le serveur MCP local, ses permissions et la conservation de l’historique ont leurs propres réglages. Le fournisseur d’images et ComfyUI gardent chacun leurs options de connexion et de génération.

Dans Serveur MCP, choisissez le profil. Free utilise l’adresse locale seule et s’applique par défaut. Local contrôlé utilise l’adresse et vérifie les autorisations de modification et d’accès aux fichiers. Jeton seul exige un jeton Bearer et autorise toutes les opérations exposées. Protégé exige un jeton et vérifie les deux autorisations. Dans les profils contrôlés, l’accès aux fichiers couvre aussi le pilotage des menus et des entrées qui peuvent lancer une commande de fichier.

Si le champ de clé demande une variable d’environnement, saisissez son nom et définissez sa valeur dans l’environnement de lancement de Shaderixel. Gardez cette valeur hors des workflows exportés, des noms de fichier et des captures.

## Fichiers conservés et bibliothèques utilisateur {#saved-files-and-user-libraries}

- shaderixel_settings.json conserve les préférences d’interface, de tablette, d’historique et d’IA dans le dossier de configuration actif. L’écriture passe par un fichier temporaire avant remplacement.
- shaderixel_layout_v12.ini et layouts/ dans ce dossier conservent disposition et espaces de travail nommés.
- shaderixel.log se trouve dans le dossier de journaux actif. Utilisez celui de l’installation que vous diagnostiquez.
- Une installation CyInstaller utilise les chemins de configuration, données, cache et journaux inscrits dans son reçu. Le setup Windows standard utilise %APPDATA%\Shaderixel pour la configuration, %LOCALAPPDATA%\Shaderixel pour les données, puis %LOCALAPPDATA%\ShaderixelCache et %LOCALAPPDATA%\ShaderixelLogs pour le cache et les journaux. Les dossiers Functions, Templates, SmartMaterials et Plugins utilisateur sont sous les données.
- Une copie de développement ou ancienne copie portable Windows garde configuration et journaux près de l’exécutable, avec les données sous %LOCALAPPDATA%\Shaderixel. Une compilation Linux native de développement utilise les dossiers XDG de configuration, données, cache et état.
- Les copies portables gérées résolvent configuration, données, cache et journaux sous UserData/ dans leur propre dossier, même après déplacement. Une installation .deb conserve les dossiers XDG habituels par utilisateur.
- CyInstaller gère son cache de téléchargement et ses préférences de mise à jour ; l’ancien dossier Updates de Shaderixel ne décrit plus le parcours d’installation actuel.

Avant transfert ou réinitialisation, fermez l’application et copiez les fichiers en lieu sûr. Préservez séparément les bibliothèques. Renommez un fichier de réglages/disposition sauvegardé pour repartir à neuf puis restaurez le nécessaire. Réinitialiser les panneaux ne répare pas un graphe ni une ressource absente.

## États de mise à jour {#update-states}

1. Ouvrez Aide > Rechercher des mises à jour. Le panneau propose la recherche au démarrage et les préférences de préversion.
2. Rechercher maintenant demande au moteur CyInstaller installé de consulter le canal configuré. Un résultat à jour se distingue d’une erreur de connexion ou de signature.
3. Choisissez Ouvrir CyInstaller pour poursuivre dans sa fenêtre de mise à jour. Le moteur gère téléchargement, vérification, installation et retour arrière ; choisir Plus tard permet de continuer à travailler.
4. Lorsque CyInstaller demande la fermeture, enregistrez normalement les documents ouverts. Le dialogue enregistrer/abandonner/annuler reste disponible ; Annuler garde l’éditeur ouvert.
5. Terminez l’installation et vérifiez la version dans À propos. Si une récupération du démarrage est nécessaire, suivez la fenêtre de récupération CyInstaller.

Chaque copie portable gérée utilise son moteur _cyinstall/ et se met à jour indépendamment. Le mode de vérification GitHub utilise le dépôt public configuré, HTTPS et SHA-256, sans signature Ed25519. Une ancienne installation Inno Setup ou un portable non géré demande une nouvelle installation/extraction dans un dossier vide distinct et une migration explicite des préférences. Une installation CyInstaller déjà fondée sur Ed25519/racine refuse la mise à jour ordinaire vers le mode GitHub ; conservez ses données et utilisez une installation neuve distincte. La recherche au démarrage n’autorise pas une installation sans intervention. Un poste hors ligne peut conserver sa version actuelle et réessayer plus tard.

[Dépannage et récupération](doc:recovery)
[Configuration IA](doc:ai)
[Répertoire des panneaux](doc:panels)
