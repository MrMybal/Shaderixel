# CyInstaller dans Shaderixel

[English](CYINSTALLER.md) · [Français](CYINSTALLER.fr.md)

Shaderixel 0.1.0-alpha.20261222 utilise le moteur CyInstaller 0.1.1 publié.
L’identifiant permanent reste `mrmybal.shaderixel` et le dépôt public de
distribution reste [MrMybal/Shaderixel](https://github.com/MrMybal/Shaderixel).
Les versions du moteur et de l’application sont indépendantes.

## Premier basculement

<a id="installation-location"></a>

### Emplacement et copies existantes

Le nom du produit, des raccourcis et de la désinstallation Windows est
**Shaderixel**. Une nouvelle installation personnelle propose
`%LOCALAPPDATA%\Programs\Shaderixel` sous Windows et
`$HOME/.local/opt/Shaderixel` pour le `.run` Linux. Le dossier parent reste le
même. L’assistant autorise un autre emplacement accessible en écriture (`--dir`
en mode silencieux) ; Program Files n’est pas imposé. Une première installation
refuse un dossier occupé. Le `.deb` conserve son chemin de paquet natif
`/opt/mrmybal.shaderixel`.

Une installation gérée conserve son chemin enregistré, y compris un ancien
dossier `Shaderixel Alpha CyInstaller`. Pour la mettre à jour sur place, activez
les préversions, recherchez les mises à jour dans Shaderixel et choisissez
**Ouvrir CyInstaller**. Enregistrez vos documents avant de confirmer l’opération.
Après le redémarrage, vérifiez la version dans **À propos de Shaderixel**.

Pour changer l’emplacement installé, fermez Shaderixel et son updater, puis
sauvegardez réglages, bibliothèques, projets et fichiers personnels hors des deux
dossiers de programme. Utilisez le désinstalleur normal de cette installation en
conservant configuration et données (CLI : `_cyinstall/cyinstall uninstall --yes`, avec `.exe` sous Windows). Vérifiez que la destination est
vide, puis lancez le setup hors ligne corrigé dans ce dossier, avec le même
périmètre personnel. Rouvrez vos projets et vérifiez les préférences avant de
retirer la sauvegarde. Ne renommez pas les dossiers installés, ne modifiez ni
reçus ni registre et n’inventez pas un suffixe pour éviter une cible occupée.
Les portables gardent leur déplacement pris en charge du dossier complet.

Le manifeste contient explicitement `"signing": {"mode":"github"}`. La confiance
repose sur le dépôt GitHub configuré, HTTPS et les empreintes SHA-256. Cette
distribution n’utilise ni signature Ed25519 ni clé privée de signature. Il ne
s’agit pas non plus d’une signature Authenticode : Windows peut afficher son
avertissement habituel d’éditeur inconnu.

Les anciennes releases publiques utilisent Inno Setup ou un ZIP non géré. Fermez
l’ancienne copie et sauvegardez projets et bibliothèques hors du programme.
Si elle occupe la destination voulue, utilisez son désinstalleur vérifié en
préservant les données personnelles, puis confirmez que la cible est disponible
avant le nouveau setup. Vous pouvez aussi extraire un portable géré dans un
dossier vide distinct. Gardez la sauvegarde et l’ancien installeur de confiance
jusqu’à vérification des documents et préférences. Aucun ancien désinstalleur
n’est lancé automatiquement.

Les builds locaux d’intégration CyInstaller Ed25519 n’ont pas été publiés comme
release publique de cette application. Si vous en avez installé un manuellement,
sa politique de confiance refuse un retour au mode GitHub par mise à jour
ordinaire. Ne supprimez ni ne modifiez son reçu pour contourner ce contrôle.
Commencez par un nouveau portable géré distinct, conservez l’ancienne copie et
importez explicitement ses données. Son reçu et son moteur locaux sont
indépendants d’un enregistrement installé existant portant le même identifiant.
Un second dossier installé ne constitue pas une migration parallèle de confiance.

Après fermeture des deux copies, l’outil du dépôt copie les préférences sans
remplacer les fichiers cibles, avec une sauvegarde indépendante et neuve :

```text
python tools/migrate_cyinstaller.py --from ANCIEN_DOSSIER --binding NOUVEAU_DOSSIER/_cyinstall/app-install.json --backup SAUVEGARDE_EXTERNE_NEUVE
```

Pour un nouveau portable, ajoutez `--from-user-data ANCIEN_DOSSIER_BIBLIOTHEQUE`
pour importer la bibliothèque choisie dans ses données locales. Sous Windows,
l’ancien dossier partagé est `%LOCALAPPDATA%\Shaderixel`. Cette copie est
explicite : extraire un ZIP ne collecte pas automatiquement les fichiers privés
du poste. Les fichiers déjà présents à destination gagnent et la source reste
intacte. L’outil migre les données, pas la confiance ni les enregistrements des
exécutables.

## Données et copies portables

Les chemins installés Windows restent `%APPDATA%\Shaderixel` pour la configuration
et `%LOCALAPPDATA%\Shaderixel` pour les bibliothèques. Cache et journaux sont sous
`%LOCALAPPDATA%\ShaderixelCache` et `%LOCALAPPDATA%\ShaderixelLogs`.

Un portable géré possède son `CyInstallerUpdate.exe` sous Windows ou
`CyInstallerUpdate` sous Linux, `_cyinstall/portable.json` et le reçu relatif
produit par le moteur. Réglages, bibliothèques, cache et journaux se trouvent dans
`UserData/config`, `UserData/data`, `UserData/cache` et `UserData/logs` de **cette
copie**. Le dossier `exports` est également conservé lors des mises à jour et
retours arrière. Déplacez le dossier complet. Une copie ne doit ni rechercher une
installation globale par identifiant ni utiliser l’updater d’une autre copie.

Un `.deb` Linux s’installe sous `/opt/mrmybal.shaderixel` ; l’application conserve
les données XDG habituelles par utilisateur, sans préférences personnelles sous
les chemins `/etc` ou `/var` du paquet. Un `.run` utilise ses chemins enregistrés.
Gardez le même format installé lors d’une mise à jour. Aucun dépôt APT éditeur
n’est configuré : CyInstaller vérifie le `.deb` GitHub puis demande à APT
d’installer ce fichier local. Voir les [prérequis Linux](LINUX.fr.md).

## Fonctionnement et récupération

Toutes les commandes de mise à jour passent par `_cyinstall/cyinstall` et
`cyinstall-ui` de cette installation/copie, avec `.exe` sous Windows. L’adaptateur
appelle `startup`, `check --auto` ou `check` explicite, puis `confirm` après une
initialisation réussie. Le code `103` demande la récupération du démarrage. Une
erreur reste une erreur, et non un résultat « à jour ».

**Ouvrir CyInstaller** lance `cyinstall-ui update ui --wait-pid PID --relaunch`.
**Plus tard** laisse l’application utilisable. Lorsque l’installation demande la
fermeture, le parcours normal enregistrer/abandonner/annuler reste actif. Annuler
un document modifié empêche son remplacement. Le moteur relaie
`--cy-updated-from`, conserve la version précédente lorsqu’elle est disponible et
propose le retour arrière. Mise à jour et retour arrière portables restent locaux
après déplacement du dossier.

Une désinstallation normale conserve configuration/données et fichiers non
gérés. Un nettoyage complet peut supprimer les fichiers personnels placés dans
le programme ; gardez les projets ailleurs et retenez explicitement les catégories
de configuration/données si nécessaire.

## Fabriquer les releases localement

Le manifeste partagé déclare les deux systèmes et le mode GitHub explicite.
`.cyinstaller/engine-lock.json` épingle les archives publiées et leurs SHA-256.
`tools/fetch_cyinstaller.py` contrôle les archives et les octets des exécutables
extraits avant leur utilisation. L’accès au dépôt privé du moteur n’est nécessaire
qu’à la fabrication ; aucun identifiant n’est enregistré dans le logiciel livré.

```text
python tools/fetch_cyinstaller.py --platform win-x64
python .CyDocBuild/build_manual.py
python tools/package.py --source-only-unreal --name Shaderixel-0.1.0-alpha.20261222-windows-x64
python tools/build_cyinstaller.py --package dist/Shaderixel-0.1.0-alpha.20261222-windows-x64
```

Sous Linux, utilisez `tools/build_cyinstaller_linux.py` avec le build natif et le
SDK Slang. Il produit `.run`, `.deb`, ZIP portable complet et payload portable.
Construisez chaque cible avec son moteur, réunissez les fichiers compatibles et
régénérez le `update.json` commun avec `cyinstall release-manifest`, puis un seul
`SHA256SUMS.txt` final. Publiez les `*-portable.zip` destinés aux utilisateurs
**et** les `*-portable-payload.zip` destinés à l’updater, les payloads ordinaires,
moteurs, setups, `cyinstaller.json`, `update.json` et empreintes. Provenance de
build, rapports, identifiants et fichiers privés ne sont pas des assets.

Rassemblez les deux dossiers de release sur une même machine, puis lancez cette commande. Elle vérifie les fichiers, reconstruit le manifeste commun et écrit les empreintes dans un nouveau dossier.

```text
python tools/combine_cyinstaller.py --windows dist/cyinstaller/v0.1.0-alpha.20261222 --linux dist/linux-local --out dist/release-20261222
```

Aucune clé, option `--key`, étape de signature ni vérificateur externe n’est
nécessaire. Ne donnez pas une ancienne release signée à `--previous` pour contourner
sa politique de confiance. Cette fabrication ne demande aucun GitHub Actions.

## Essais isolés

Utilisez `CYI_SANDBOX`, des releases locales et des données temporaires dédiées.
Testez les vrais setups, la commande de mise à jour de l’application, deux copies
portables indépendantes, leurs déplacements, l’altération SHA-256, la conservation
des données, la confirmation du démarrage et le retour arrière disponible. Testez
le `.deb` avec le gestionnaire de paquets dans l’environnement Linux existant,
sans dépôt APT éditeur. N’utilisez pas les installations personnelles et ne générez
pas de clés pour les essais en mode GitHub.
