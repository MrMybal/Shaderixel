# Shaderixel — Architecture

Éditeur d'images natif (C++20), entièrement calculé sur GPU. Il est le successeur
autonome de l'éditeur Document de CyTexture (plugin Unreal).

## Principes

1. **Le graphe nodal est la seule vérité.** Un document en mode *Calques* génère
   son graphe à partir de la pile (`Document::RebuildFromLayers`). Un document en
   mode *Nodal* édite le graphe directement. Calques → nœuds est toujours possible ;
   nœuds → calques ne l'est que si le graphe est encore une pile linéaire
   (`ExtractLayers`), sinon la conversion est refusée avec la raison.
2. **Tout est un compute shader.** Fusion, effets, pinceau, dégradé, affichage,
   miniatures, import et export passent tous par des dispatchs compute.
3. **Rien n'est recalculé sans raison.** Chaque nœud a une signature de contenu
   (paramètres + signatures des entrées + versions des surfaces). Une image
   immobile coûte 0 dispatch, et un trait de pinceau ne recalcule que l'aval.
4. **Jamais de blocage de l'UI.** Slang compile sur un thread dédié, avec un cache
   DXIL sur disque. Les lectures GPU→CPU (pipette, export) sont asynchrones.

## Arborescence

| Dossier | Rôle |
|---|---|
| `src/gpu/Device.*` | Couche D3D12 : swapchain à faible latence, tas de descripteurs, ring d'upload, root signature universelle, readbacks |
| `src/gpu/ShaderSystem.*` | Slang → DXIL asynchrone, `#include` maison, rechargement à chaud, cache disque |
| `src/doc/Document.*` | Calques, graphe, surfaces, conversions de mode |
| `src/doc/Effects.*` | Format d'effet (métadonnées `//@`), bibliothèque, génération du code |
| `src/doc/History.*` | Annuler/rétablir : instantanés d'état + régions de pixels sur GPU |
| `src/render/Renderer.*` | Évaluation du graphe avec cache, affichage, pinceau, dégradé, import/export |
| `src/ui/*` | Interface Dear ImGui (docking) : canevas, calques, graphe, propriétés... |
| `src/platform/*` | Fenêtre Win32, entrée tablette (pression + historique haute fréquence), dialogues |
| `src/doc/EffectGraph.*` | Graphes d'effets visuels → code d'effet ; export matériau Unreal |
| `src/doc/DocFile.*` | Format `.sxl` |
| `src/io/*` | Import PSD, rendu du texte (stb_truetype) |
| `src/ai/*` | Registre et serveur MCP natifs, protocole des plugins Python, clients des services d’image |
| `src/mesh/*`, `src/render/MeshPaint.*` | Maillages, vue 3D, cuisson UV, pinceau projeté |
| `shaders/` | Noyaux intégrés (`composite`, `brush`, `display`...) |
| `shaders/effects/` | Bibliothèque d'effets : un fichier = un effet, rechargés à chaud |

## Données

- Les couleurs internes sont **linéaires, en alpha prémultiplié**, en RGBA16F
  (« 16 bits ») ou RGBA32F (« 32 bits »).
- Les modes de fusion travaillent sur les couleurs non prémultipliées, puis
  appliquent la composition W3C. L'option « fusion en gamma » reproduit le rendu
  de Photoshop ; sinon, la fusion est physiquement linéaire.
- Une `Surface` est une texture GPU plus une version. Calques et nœuds la
  référencent par identifiant. Les instantanés d'annulation copient l'état, pas
  les pixels.

## Écrire un effet

```hlsl
//@name Mon effet
//@category Personnalisé
//@param amount float 0.5 0 1 "Quantité"
//@param tint color 1 0.5 0.2 1 "Teinte"
//@input Image            (facultatif : 1 entrée par défaut, //@generator = 0)
//@passes 2               (facultatif : multi-passes, Prev() lit la passe précédente)
//@premultiplied          (facultatif : flous, déformations)
float4 Effect(EffectContext ctx)
{
    float4 c = Input(0, ctx.px);
    return float4(lerp(c.rgb, c.rgb * tint.rgb, amount), c.a);
}
```

Ce même format sert à trois choses :

- les fichiers de `shaders/effects/` ;
- les nœuds « HLSL personnalisé » stockés dans le document ;
- plus tard, l'éditeur d'effets visuel (façon éditeur de matériaux d'Unreal), qui
  générera ce code.

Pour tester toute la bibliothèque : `Shaderixel.exe --test-effects`. Ajoutez un début
d’identifiant (`sx_`) pour quelques effets, ou une part (`1/3`) pour partager le travail
entre plusieurs processus.

## IA et MCP

Le chat intégré, `ShaderixelCli` et les clients MCP utilisent le registre CyMCPSDK.
Les opérations sur le document et le GPU passent par la file du thread principal.
Le serveur écoute sur `127.0.0.1`. Free est le profil par défaut, avec la politique
`Policy::allow_all()` et le transport sans jeton. Local contrôlé et Protégé appliquent
les permissions de Shaderixel. Jeton seul et Protégé authentifient les requêtes par
un jeton propre à l’instance. Les plugins
Python lancés par Shaderixel conservent leur protocole et leur jeton distincts.
[Guide de démarrage et des permissions](ASSISTANT_MCP.fr.md)

## Automatisation

```
Shaderixel.exe --test-effects [sx_|1/3]     compile les effets, résultat dans shaderixel.log
Shaderixel.exe --demo [nodes|select|transform|retouch|groups|save|image|curves|effectgraph|text|shapes|mesh] --capture out.png [--frames N]
Shaderixel.exe --mcp                        démarre le serveur local avec les droits configurés
Shaderixel.exe --ai-test                    démarre le serveur local avec le profil configuré (tests)
Shaderixel.exe image.png                    ouvre une image
```

## Rendu par tuiles (grands documents)

Au-delà de ~36 MP (`Document::tiled`), `Renderer::Evaluate` passe par `TiledEval.cpp` :
pas de cache plein format par nœud, seule l'image finale est conservée. Chaque tuile de
512 px est évaluée récursivement avec des textures transitoires ; un effet demande ses
entrées sur la tuile élargie de son halo (`//@halo`), les noyaux travaillant en
coordonnées absolues du document (origines passées en constantes). Un effet `full`
reçoit ses entrées du chemin classique (cache plein format).
Invalidation : hash de structure (graphe + paramètres) → toutes les tuiles ; sinon les
`dirtyRects` des surfaces élargis du halo cumulé. Budget de 16 tuiles par frame, zone
visible en premier ; `EvaluateComplete` force la fin (export, pipette, sélections).
Vérification : `--demo tiles` (comparaison tuiles / complet), `--demo 16k`.

## Surfaces creuses

Les textures d'au moins ~36 MP (sans usage RT/profondeur) sont des ressources réservées
D3D12 (tier 2 : lecture hors tuile mappée = 0). `Device::MapRect` adosse des tuiles de 64 Ko
prises dans des tas de 32 Mo partagés ; les nouvelles tuiles sont mises à zéro dans une liste
exécutée avant la liste principale de la frame (état de départ de la ressource suivi par
`frameStartState`). Une écriture UAV mappe par défaut toute la texture ; `uavRect` /
`uavNoMap` / `MapDabs` limitent le mapping aux zones réellement non nulles (pinceau,
retouche, import, formes, effacements). Les copies et `Upload` ne transfèrent que les tuiles
utiles. Les tuiles reviennent au pool à la destruction (libération différée).
Test : `--sparse-threshold 100000 --demo tiles` doit donner les mêmes sommes de contrôle
que `--demo tiles`. `SX_D3D12_DEBUG=1` active la couche de debug D3D12.

## Backends GPU

`gpu/Device.h` expose une API neutre ; l'implémentation est choisie à la compilation :
`DeviceD3D12.cpp` (Shaderixel.exe) ou `DeviceVulkan.cpp` (ShaderixelVk.exe, `SX_VULKAN`).
Vulkan 1.3 : rendu dynamique, synchronization2, push descriptors (layout universel :
t0-7 → bindings 0-7, u0-3 → 16-19, b1 → 33, samplers statiques s0-2 → 48-50 immuables),
descripteurs nuls (robustness2), constantes racine b0 → push constants. Les shaders sont
communs : `ShaderSystem` compile en DXIL ou SPIR-V (`ForceDXLayout` pour garder l'agencement
des cbuffers D3D) et réécrit les `register()` en `[[vk::binding]]` / `[[vk::push_constant]]`.
Toutes les images Vulkan vivent en layout GENERAL ; une barrière mémoire complète sépare
les opérations successives. Les dépendances (external/vulkan-headers, external/volk) ne
sont nécessaires qu'à la compilation ; à l'exécution seul le pilote (vulkan-1.dll) est requis.
Validation : `--dump-image <png>` écrit le composite du document au moment de la capture,
pour comparer les deux backends (`SX_VK_VALIDATION=1` active la couche de validation si installée).
