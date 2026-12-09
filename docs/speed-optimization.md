# Revue de performance & plan d'optimisation

Branche : `speed-opt`. Date : 2026-12-08.
Périmètre : ce dépôt (`src/`, `config/hooks/`, `tools/`, `scripts/`, `CMakeLists.txt`)
et le framework `ext/ndsrecomp` (runner + recompiler) tel qu'il est épinglé par
le sous-module.

---

## 0. Résumé exécutif

Le chemin chaud d'un jeu récompilé en statique se répartit en trois blocs :

1. **Thread d'émulation** — code ARM9/ARM7 récompilé + les *hooks* natifs de ce
   dépôt (`src/hooks/`, 44 fichiers, ~11,8 k lignes) qui remplacent des boucles
   invitées coûteuses (recherche dans le tas, crénage, blit 4bpp, envoi GXFIFO,
   attente de box-test). C'est là que se trouve l'essentiel de la marge
   restante **propre à DQ9**.
2. **Thread frontend / présentation** — composition des deux écrans, découpe du
   HUD de combat, insertion du 2e écran (`screen_layouts.cpp`), upscale,
   présentation. Plusieurs passes **par pixel et par frame** sur 256×192 y sont
   encore du C++ scalaire non optimisé.
3. **Coût hôte du framework** — dispatch (~30 % du temps CPU d'après
   `ext/ndsrecomp/docs/host_optimization_strategy.md`), helpers ABI par
   instruction (14,8–19,3 %), scanlines GPU2D (5,6–9,8 %). Ce bloc appartient à
   `ndsrecomp`, pas à ce dépôt, mais il domine le budget.

Trois leviers ressortent, par rapport gain / risque / effort :

| Levier | Gain attendu | Risque | Effort |
|---|---|---|---|
| **PGO du runner** (déjà outillé dans le framework, jamais activé par `scripts/build.py`) | **−5 à −10 %** mesuré sur MPH (`docs/pgo_release_pipeline.md`, §Measured result) | très faible (aucun changement sémantique) | 2–3 j |
| **Composition du 2e écran** (`OutsideFrames`/`ClearedHoles`/`SeeThrough`) | ordre de 0,3–1,5 ms/frame en combat, mode « Over » (défaut) | faible (sortie pixel-identique exigée) | 3–5 j |
| **Hooks chauds** (crénage, tas, blit 4bpp, écritures redondantes) | 2–5× sur ces hooks ; part dans la frame **à mesurer** | moyen (sémantique invitée exacte) | 5–8 j |

**Aucune mesure n'a été faite ici** : ce dépôt exige la ROM YDQP de
l'utilisateur, absente de l'espace de travail. Tous les chiffres ci-dessous sont
soit sourcés (documents du framework), soit explicitement étiquetés *hypothèse*.
Le plan commence donc par un milestone d'instrumentation (M0).

---

## 1. Méthode et limites

Ce qui a été lu :

- `src/main.cpp`, les 43 fichiers de `src/hooks/`, `config/hooks/*.toml`
  (2311 lignes de manifestes, 81 sites de hook), `game.toml`, `CMakeLists.txt`,
  `scripts/build.py`, `tools/gen_bank.py`, `tools/static_scan_dq9.py`.
- Côté framework : `recompiler/armv4t/runtime_arm.h` (accès bus inline),
  `runner/src/dispatch_lookup.h`, `runner/src/dispatch_stats.h`,
  `runner/src/title_settings.cpp` (API d'état partagé), `cmake/NdsJobPools.cmake`,
  `cmake/NdsCompilerCache.cmake`, et les documents de performance
  (`host_optimization_strategy.md`, `pgo_release_pipeline.md`,
  `performance-burndown.md`, `subsystem-performance-burndown.md`,
  `dispatch_architecture.md`, `scheduler_design.md`).

Limites :

- Pas de ROM → pas d'exécution, donc **pas de profil**. Les hotspots ci-dessous
  sont déduits du code et des commentaires de manifeste (qui citent des profils
  antérieurs, ex. `performance-20261111-180942.jsonl` pour le blit 4bpp).
- Les submodules ont été récupérés à leur commit épinglé ; les mesures du
  framework (MKDS, MPH) ne sont pas transférables telles quelles à DQ9.

Politique de validation rappelée par `ext/ndsrecomp/AGENTS.md` : pas de matrices
de benchmark, pas de legs multi-plateformes ; une paire A/B interleavée suffit,
et une seule exécution de gameplay. Le plan s'y conforme.

---

## 2. Carte des coûts (ce qui tourne et à quelle fréquence)

Budget : 16,7 ms par frame à 60 Hz. En mode **60 FPS « Accurate »**, le jeu fait
une passe par VBlank et l'ARM9 émulé tourne à **2× l'horloge matérielle**
(`src/hooks/frame_rate.cpp:118`, `Dq9FrameRate`), et **4×** dans un grotto avec
« Whole grottoes » actif (`src/hooks/grotto_draw.cpp`). Le coût hôte de
l'émulation est donc directement multiplié dans ces modes : la marge se gagne
d'abord sur le travail ARM9 par passe, pas sur le rendu.

Deux threads :

- **Émulation** : ARM9 (dispatch → banques générées → hooks `NDS_TITLE_HOOK`),
  ARM7, bus (`runtime_arm.h:339-419`), GPU3D, scheduler.
- **Frontend** : composition, découpe du 2e écran, upscale, UI, présence
  Discord (1×/s). L'échange d'état croisé est **lock-free** (atomics
  `relaxed`, `runner/src/title_settings.cpp:301-410`) : ce n'est pas une source
  de contention.

Coût d'un accès bus depuis un hook (`runtime_arm.h:339`) :

```c
static inline uint32_t bus_read_u32(uint32_t addr) {
    if (!g_runtime_deep_trace) {
        uint32_t off;
        const NdsBusFastWin* w = nds_busf_classify(addr, &off);  // ITCM/DTCM/main/WRAM
        if (w && w->data && off + 4u <= w->mask + 1u) { ... memcpy ...; return v; }
    }
    return bus_read_u32_slow(addr);
}
```

Une lecture « rapide » coûte ≈ classification (2–4 branches) + `memcpy`. Une
**écriture** coûte en plus `nds_busf_note_write` (`runtime_arm.h:316`) :
incrément de génération de page, test `code_mask`, `memset` de provenance, et
publication de code-store si la page est suivie comme code. Conséquence
importante, développée en F07 : **écrire la même valeur chaque frame n'est pas
gratuit** — cela bump les générations de page et peut invalider des caches de
dispatch.

---

## 3. Constats détaillés

Légende « Gain » : *mesuré* (source citée) ou *hypothèse* (à valider en M0/M1).

### Thread d'émulation

#### F01 — `Dq9KerningLookup` : scan linéaire, 2 décodages bus par entrée
`src/hooks/frame_rate.cpp:258` · site `config/hooks/dq9_arm9.toml:565`
Appelé **pour chaque paire de glyphes** de la fenêtre de texte et des options de
choix, **à chaque passe**. La boucle actuelle fait, par entrée :

```c
*bus_read_u16  // 1 classification + memcpy
```

soit ~10–15 instructions hôte par entrée, sur une table qui peut être longue.

- **Piste** : lire 4 octets par entrée (1 seule classification, `key | s8` tient
  dans un mot), dérouler 4 entrées par itération, sortir dès la première
  correspondance. Ensuite seulement, option d'index trié (clé → adresse) avec
  invalidation au rechargement de police.
- **Gain** : hypothèse 2–4× sur ce hook. Part dans la frame inconnue → M0.
- **Risque** : faible si l'on conserve exactement `r0-r3`, `r12`, NZCV.
- **État (2026-12-09)** : l'alignement est décidé **une fois avant la boucle**
  (la table avance de 4 octets, donc toutes les entrées ont la même
  alignement) : une seule lecture 32 bits par entrée si la table est alignée
  sur un mot, sinon les deux lectures. Le chemin aligné est **déroulé ×4**
  (quatre entrées par itération, sortie dès la première correspondance), avec
  une boucle scalaire pour le reste. `r1`, `r2`, `r3`, `r12` et NZCV sont
  écrits dans le même ordre qu'avant. L'index trié (optionnel) reste à faire.

#### F02 — `Dq9HeapBlockLookup` : 128 entrées × 2 décodages
`src/hooks/frame_rate.cpp:225` · site `dq9_arm9.toml:542`
Toute allocation/libération passe par ce hook (construction de scènes, menus,
chargement de modèle). Boucle : jusqu'à 128 entrées de 6 octets, avec
`bus_read_u16(entry+4)` puis `bus_read_u16(entry)`.

- **Piste** : une lecture 32 bits + une 16 bits par entrée (ou 8 octets groupés),
  cache direct-mapped « dernier offset → entrée » (les `free` suivent souvent
  leur `alloc`), et mémoïsation des deux littéraux (`0x01FF8914`,
  `0x01FF8918`) qui ne changent pas après l'init.
- **Gain** : hypothèse 1,5–3× sur le hook ; l'allocateur est appelé en rafale
  lors des transitions de scène.
- **État (2026-12-09)** : le drapeau est le `u16` en +4 (le code invité fait
  `ldrh r1, [r0, #4]`), donc une lecture de 32 bits en +0 ne peut pas le
  donner. L'alignement est décidé **une fois avant la boucle** : si la table
  est alignée sur un mot, trois lectures 32 bits couvrent **deux** entrées de
  6 octets (3 lectures pour 2 entrées au lieu de 4) ; sinon deux `ldrh` par
  entrée. `r1`, `r3` et NZCV reçoivent les mêmes valeurs   dans le même ordre. Un **micro-cache direct** (dernier offset → entrée,
  réutilisé tant que l'entrée reste vive) et la **mémoïsation des deux
  littéraux** (`0x01FF8914`, `0x01FF8918`, lus une seule fois) sont livrés.
  L'index trié (optionnel) reste à faire pour le crénage.

#### F03 — `Dq9Blit4bpp` : un accès bus par pixel
`src/hooks/frame_rate.cpp:299` · site `dq9_arm9.toml:585`
Le manifeste documente que la boucle invitée correspondante
(`0x0204E26C..0x0204E3BC`) **domine le profil temporel d'un menu de choix**
(profil `performance-20261111-180942.jsonl`) : options et cadre redessinés à
chaque passe. Le hook est déjà natif, mais fait `bus_read_u8`/`bus_write_u8`
par pixel — donc classification + `memcpy` + provenance d'écriture par pixel.

- **Piste** : résoudre la fenêtre de destination **une fois par ligne**
  (le buffer de tuiles est en RAM principale dans le cas courant), puis
  écrire via un pointeur direct ; garder le chemin lent dès que la cible n'est
  pas une fenêtre rapide (VRAM/palette) pour ne pas court-circuiter les effets
  GPU2D.
- **Gain** : hypothèse 2–5× sur le blit → directement le coût de redessin de la
  fenêtre de texte (qui est le poste n°1 documenté d'un menu à 60 FPS).
- **Risque** : moyen ; exige des tests de non-régression binaire sur les tuiles.
- **État (2026-12-09)** : la fenêtre de destination est résolue **une fois par
  appel** (le buffer de tuiles est en RAM principale dans le cas courant),
  puis chaque pixel ne fait qu'un test de plage `addr - 0x02000000 < 0x01000000`
  au lieu d'une classification complète. Le chemin rapide garde les mêmes
  effets de bord que `bus_write_u8` : miroir `0x027E0000`, octet, puis
  `nds_busf_note_write`. Hors RAM principale (VRAM, palette) on repasse par le
  bus. Un test de non-régression binaire (`tests/blit_4bpp_test.cpp`, cible
  `dq9_blit_4bpp`) compare le chemin rapide au chemin bus pixel par pixel sur
  3000 tuiles variées, dont un buffer hors RAM principale : égalité sur tous
  les octets de destination, le pointeur source et y. F03 est donc livré côté
  code ; le gain reste à mesurer en jeu (M0/M3).

#### F04 — Écritures redondantes qui invalident les caches de code
`src/hooks/camera_zoom.cpp:301` (`Dq9CameraDistanceFog`),
`camera_zoom.cpp:267` (`Dq9CameraDistanceFixedFogPreset`),
`src/hooks/mouse_menus.cpp:679` (`HoverTabs`)

En zoom caméra ≠ 100 %, `Dq9CameraDistanceFog` réécrit **32 octets + 2 mots
chaque frame** ; le preset de brouillard fixe recopie **13 mots chaque frame** ;
`HoverTabs` réécrit l'état d'onglet à chaque frame survolée. Or chaque
`bus_write_*` passe par `nds_busf_note_write` : bump de génération de page,
balayage `code_mask`, `memset` de provenance, et publication possible de
code-store.

- **Piste** : comparer avant d'écrire (ne publier que si la valeur change) ;
  pour la table de brouillard, calculer dans un buffer local et n'écrire que le
  diff (souvent 0–2 octets).
- **Gain** : hypothèse 0,1–0,5 ms/frame en zoom/brouillard, plus un bénéfice
  indirect (moins d'invalidation de dispatch). Zéro impact visuel attendu.
- **Risque** : très faible.
- **État (2026-12-09)** : gardes « écrire seulement si différent » livrées aux
  trois sites (preset, copie du preset, table de densités + shift/offset).
  Une caméra immobile n'écrit plus rien.

#### F05 — Le texte à 60 FPS refait tout le bloc de fenêtre
`src/hooks/frame_rate.cpp:165` et `:187`
`Dq9TextWindowHalfRate` saute le redessin une passe sur deux, et
`Dq9TextWindowSkipUpload` saute l'upload de tuiles quand la liste de choix est
ouverte. C'est déjà une bonne optimisation. Reste une piste à évaluer
seulement si M0 montre que le texte pèse encore > 5 % : cache de tuiles de la
fenêtre avec invalidation sur changement de contenu. **Risque visuel réel** →
priorité basse.

#### F06 — `Dq9TopMapPan` / `MapBounds` recalcule les bornes chaque frame
`src/hooks/mouse_menus.cpp:857` (hook) · `:797` (`MapBounds`)
`MapBounds` boucle sur les pièces de carte placées (jusqu'à 256), avec ~5
lectures bus par pièce, **à chaque frame** où la carte du haut est affichée,
alors que les bornes ne dépendent que de données statiques de la carte.

- **Piste** : mémoriser `(id, zoom, originX, originY, placed, count)` (la clé
  existe déjà pour le reset du pan, `mouse_menus.cpp:857`) et ne recalculer que
  si la clé change.
- **Gain** : hypothèse 0,1–0,4 ms/frame sur la carte du champ.
- **Risque** : très faible.
- **État (2026-12-09)** : livré. La clé passe de 6 à 8 mots (elle inclut la
  table des pièces et son compte) et les bornes sont calculées une fois par
  clé, pas à chaque frame.

#### F07 — `Dq9TopScreenClick` : `FieldBusy` + `TabRow` + `HoverTabs` chaque frame
`src/hooks/mouse_menus.cpp:730`, `:640`, `:679`
~15–30 lectures bus par frame de champ, plus un `std::memcpy` d'un float
(`HoverTabs`) et des écritures d'état d'onglet.

- **Piste** : sortie rapide si le pointeur n'est pas dans la bande des onglets
  **et** qu'aucun onglet n'est levé ; `std::bit_cast<float>` au lieu de
  `memcpy` ; mémoïser `*(field+14032)`.
- **Gain** : hypothèse 0,05–0,2 ms/frame en champ.
- **État (2026-12-09)** : sortie rapide livrée (pointeur hors de l'écran et
  aucun onglet levé par le survol : la boucle ne lirait rien d'utile) et
  `std::bit_cast<float>` remplace le `memcpy`.

### Thread frontend / présentation

#### F08 — Composition du 2e écran : plusieurs passes pleine image par frame
`src/hooks/screen_layouts.cpp:190` (`SeeThrough`), `:245` (`ClearedHoles`),
`:305` (`OutsideFrames`), appelées depuis `InsetOverlay` (`:732`, appels
`:739` et `:752-753`).

En mode « Over » (**valeur par défaut**, `kSecondScreenOver`), chaque frame
présentée en combat fait :

1. `SeeThrough` : une passe complète de 256×192 pour détecter un écran noir,
   puis une passe complète d'écriture avec, **par pixel** :
   `std::min({r,g,b})` (initializer_list → tableau sur pile + appel), deux
   divisions, `t*t`, `/65536`.
2. `OutsideFrames` : une passe complète pour `peak`, puis un flood-fill complet
   (pile + boucle) avec `FramePixel`/`FillPixel` qui refont encore
   `std::min`/`std::max` en initializer_list par pixel visité.
3. `ClearedHoles` : `seen.assign(49152, 0)` **par frame**, un balayage complet de
   l'image, et un `std::find` dans une boucle à 4 directions par pixel de trou.

C'est du C++ scalaire à ~50 k pixels/frame, sur le thread de présentation, dans
le mode par défaut.

- **État (2026-12-08)** : l'arithmétique par pixel est livrée et prouvée.
  a. La rampe d'alpha est une **table de 256 entrées** construite une fois par
     frame (`BuildAlphaTable`), plus de division par pixel ; un écran noir
     (fondu, entrée en combat) court-circuite la table.
  b. `std::min({...})`/`std::max({...})` remplacés par `ChannelMin`/
     `ChannelMax` (comparaisons) dans `SeeThrough`, `FramePixel`, `FillPixel`
     et le calcul de `peak`.
  Les deux vivent dans `src/hooks/screen_layouts_math.h` et sont confrontés aux
  expressions d'origine sur **tout l'espace d'entrée** par
  `tests/screen_layouts_math_test.cpp` (`ctest -R dq9_layout_math`) : égalité
  bit à bit des canaux sur les 16 777 216 pixels, de la rampe sur les 256
  canaux × 256 remplissages, et des pixels composés `alpha << 24 | rgb`.
- **Pistes restantes** (elles changent la structure, pas l'arithmétique) :
  c. ~~sortie rapide de `OutsideFrames` quand le HUD est vide~~ **rejetée** :
     sans cadre ni remplissage, le flood-fill venu des bords efface tout
     l'écran ; sauter la découpe afficherait le 2e écran en entier — pas
     équivalent.
  d. réutiliser `seen` entre frames (un seul `assign` au changement de largeur)
     et n'effectuer `ClearedHoles` que si le flood a réellement effacé des
     pixels ;
  e. en mode 30 Hz (« Off »/« Fast »), ne recalculer l'alpha que lorsque le
     buffer source change (génération), la 2e image à 60 Hz ne faisant que du
     sur-échantillonnage ;
  f. option parallèle : découper la composition en 2–4 bandes de lignes (buffers
     disjoints, aucune synchronisation interne) sur un worker.
- **Gain** : hypothèse 0,3–1,5 ms/frame en combat (poste purement hôte, donc
  visible surtout sur les machines modestes et dans le p99). L'arithmétique
  livrée en retire une part : deux divisions et deux initializer_list par pixel
  sur 49 152 pixels.
- **Risque** : faible — la partie livrée est bit-identique par construction et
  vérifiée ; les pistes d à f demandent une mesure de `InsetOverlay`.

#### F09 — `Dq9MessageTopClick` : état relu à chaque frame
`src/hooks/mouse_menus.cpp` (hook `Dq9MessageTopClick`, site
`dq9_arm9.toml:474`) — lectures du gestionnaire de messages + 1–2
`steady_clock::now()` par frame. Négligeable en soi ; à laisser tel quel sauf si
M0 le montre chaud.

#### F10 — Présence Discord
`src/hooks/discord_presence.cpp` : lecture **1×/s sur le thread frontend**, avec
confirmation en deux lectures pour éviter les états transitoires. Déjà optimal.
Aucune action.

### Compilation / itération (temps développeur)

#### F11 — PGO du runner : outillé, jamais activé
`scripts/build.py` (`build_runner`, lignes ~406-470) ne passe **jamais**
`NDS_PGO_MODE`, alors que `ext/ndsrecomp/runner/CMakeLists.txt:256` l'expose
(OFF/GENERATE/USE) et que le pipeline est mesuré :

| route | phase | delta PGO |
|---|---|---|
| adventure | settle / walk / steady | **−5,95 % / −6,79 % / −6,80 %** |
| attract | 4 fenêtres | −2,84 % à **−10,21 %** |
| moyenne | | **−6,0 à −6,5 %** |

(`ext/ndsrecomp/docs/pgo_release_pipeline.md`, MPH, i9-9900K, A/B interleavé
5 legs, état invité identique sur 7 checkpoints, binaire légèrement **plus
petit**.) Les flags PGO sont `PRIVATE` au runner : les banques générées ne sont
**pas** recompilées, donc le coût est marginal.

- **Piste** : option `--pgo` dans `scripts/build.py` (3 passes, même répertoire
  de build, `NDSRECOMP_COMPILER_CACHE=OFF`, `NDS_PGO_REQUIRE_PROFILE=ON`,
  `NDS_PGO_PARTIAL_TRAINING=ON`), + routes d'entraînement scriptées via le
  serveur de debug (field ville, combat, menus, titre).
- **Gain** : **mesuré −6 %** sur un autre titre ; à confirmer sur DQ9.
- **Risque** : faible ; contrainte : arrêt propre du process (sinon pas de
  `.gcda`).

#### F12 — Parallélisme de compilation plafonné à 6, sans heuristique mémoire
`scripts/build.py:551` : `--jobs` défaut = `min(cpus, 6)` ; `CMakeLists.txt`
passe cette valeur à `NDSRECOMP_COMPILE_JOBS`, qui borne **aussi** les TU
ordinaires (`cmake/NdsJobPools.cmake:44`). Sur une machine 16–32 cœurs, un
build propre de ~1 Go de C utilise donc 6 compilateurs.

- **Piste** : `--jobs auto` = `clamp(cpus, 4, 1 + RAM_dispo/1.6 Go)` en gardant
  le pic mémoire documenté (~3,15 Go à 4 jobs sur Windows, cf.
  `docs/BUILD_PERFORMANCE.md`), plus `LINK_JOBS=1` inchangé.
- **Gain** : hypothèse 1,5–3× sur le temps de build propre sur grosse machine,
  **sans changer les artefacts** (à vérifier par hash).

#### F13 — Cache de compilation non vérifié au démarrage
`cmake/NdsCompilerCache.cmake` détecte `sccache`/`ccache` en `AUTO`.
`check_deps()` (`scripts/build.py:155`) ne le signale pas. Ajouter un message
explicite (« ccache absent : les rebuilds seront 2–4× plus lents ») coûte 5
lignes et évite des heures perdues.

#### F14 — `RelWithDebInfo` par défaut pour les builds de perf
Les banques ont déjà `-g0` (`CMakeLists.txt`, `-w -O2 -g0`) ; c'est le runner qui
garde `-g`. Pour les campagnes de mesure, `--release` réduit la taille du binaire
et le temps de link (pas le temps d'exécution). À documenter dans le protocole
de mesure plutôt qu'à changer par défaut.

#### F15 — Options déjà testées et **rejetées** (ne pas refaire)
- `-O3` sur les banques générées : rejeté, build non terminé à 10 min
  (`docs/host_optimization_strategy.md:409`). Ne revenir qu'avec des shards plus
  petits.
- LTO global du runner : archive de 663 Mo, pas de binaire lié.
- Cache exact des deadlines du scheduler : +2,21 % de CPU (rejeté).
- Régions CPU « connectées » : −52 % de dispatches mais +3,25 % de CPU au
  repeat (rejeté).
- Tout cela est documenté : le plan **réutilise** ces verdicts.

### Framework (hors dépôt, mais décisif)

#### F16 — Le dispatch et l'ABI par instruction dominent
`docs/host_optimization_strategy.md` : dispatch 29,7–31,7 %
(`runtime_dispatch`, `lookup_static_cached` jusqu'à 16,6 % seul), helpers ABI
14,8–19,3 % (`runtime_should_yield`, `runtime_code_cycles`, `runtime_tick`,
`runtime_mem_cycles`), GPU2D 5,6–9,8 %.

Actions **côté ndsrecomp** (items 11/13/16/19/27 du burndown) ; côté DQ9 on peut
seulement : (a) vérifier via `dispatch_stats` qu'aucune instruction n'est
interprétée (Tier 3) et que `cache_slow_*` reste marginal, (b) s'assurer que
`--coalesce-fallthroughs` et `--stable-address-shards` sont bien effectifs
(c'est le cas dans `CMakeLists.txt`), (c) mesurer l'effet d'un LTO **scopé** au
runner (clang `-flto=thin` sur Linux/macOS, chemin différent du LTO GCC rejeté).

#### F17 — Mode 60 FPS = 2× (voire 4×) de travail ARM9
`src/hooks/frame_rate.cpp:118`. À 60 FPS « Accurate », le budget hôte double.
Pistes : rendre « Fast » (interpolation GPU, déjà là) le défaut sur machines
faibles, et/ou ne doubler l'horloge qu'en champ (pas dans les menus statiques où
la passe tient déjà largement). À valider par mesure : le risque est un
changement de vitesse de jeu perçu.

#### F18 — Chargement / démarrage
Premier lancement : unpack de la ROM (`tools/prepare_dq9.py`, `nds_folder.py`) —
une fois. Ensuite : scan statique ~10 s (mis en cache par contenu),
`gen_bank.py` saute les banques inchangées, et le runner globbe les banques au
boot. Rien de structurellement coûteux, mais un build « runner-only » après
changement de hook régénère la banque concernée (~10 min+). **Piste** :
documenter une cible `--banks-only`/`--runner-only` (déjà présente) et vérifier
que la chaîne `--preceding-dispatch` ne provoque pas de régénération en cascade
lorsqu'un hook ne modifie que le corps du handler.

---

## 4. Quick wins (chacun < 1 h, risque quasi nul)

1. ~~`std::bit_cast<float>` au lieu de `memcpy`~~ **livré** (M4).
2. ~~`std::min({...})`/`std::max({...})` → comparaisons~~ **livré**
   (`ChannelMin`/`ChannelMax`, M2).
3. ~~LUT 256 entrées pour la rampe alpha de `SeeThrough`~~ **livré** (M2).
4. Sortie rapide de `OutsideFrames` si aucun panneau/fenêtre de combat.
5. ~~Garde « écrire seulement si différent » dans `Dq9CameraDistanceFog`,
   `Dq9CameraDistanceFixedFogPreset`, `HoverTabs`~~ **livré** (M3c/M4).
6. ~~Cache des bornes de `MapBounds` par la clé déjà existante~~ **livré** (M4).
7. ~~Message explicite si `ccache`/`sccache` est absent~~ **livré** (M5).
8. ~~`--jobs auto` avec heuristique RAM~~ **livré** (M5).

---

## 5. Plan d'optimisation par milestones

Chaque milestone est indépendant, mesurable, et se termine par un critère
d'acceptation binaire. Ordre choisi pour maximiser le gain par jour et sécuriser
la mesure avant les changements risqués.

### M0 — Instrumentation & baseline (2 j)
**Objectif** : disposer d'un profil reproductible avant toute modification.
- Outil : `tools/perf_dq9.py` (livré) — lance le runner en `--interactive`,
  pilote la route via le serveur de debug, échantillonne les compteurs
  toujours actifs (`frontend_stats`, `profile`, `dispatch_stats`,
  `dispatch_timing`, `emu_attrib`, `static_coverage`) et écrit un rapport au
  format du harnais du framework.
- Documenter le protocole (hôte calme, 5 legs A/B interleavés, médiane et
  minimum, checkpoints d'état invité).
- **Acceptation** : baseline archivée ; top-10 des symboles chauds identifié ;
  part de chaque constat F01–F08 chiffrée ; **zéro** instruction interprétée
  confirmée (ou expliquée).
- **Bloquant** : nécessite la ROM de l'utilisateur.
- **État (2026-12-08)** : outillage livré et vérifié (analyse statique,
  auto-test des agrégats et du contrôle d'état invité) ; la baseline elle-même
  reste à exécuter sur une machine avec ROM. Voir §9.

### M1 — PGO runner (3 j)
- `scripts/build.py` : option `--pgo generate|use` (livrée) — 3 passes, même
  répertoire de build, `NDSRECOMP_COMPILER_CACHE=OFF`,
  `NDS_PGO_REQUIRE_PROFILE=ON`, `NDS_PGO_PARTIAL_TRAINING=ON` ; refus explicite
  si clang est sélectionné (le framework n'outille que GCC/MinGW) ; routes
  d'entraînement scriptées (boot, titre, ville, combat, menu) via
  `tools/perf_dq9.py`.
- **Acceptation** : **≥ 5 %** de réduction du temps d'émulation médian en A/B
  interleavé ; état invité identique sur ≥ 7 checkpoints (registres, pixels des
  deux écrans, compteurs d'événements) ; build OFF strictement identique au
  graphe actuel.
- **État (2026-12-08)** : outillage livré et vérifié au niveau argparse/flags ;
  les trois passes et la mesure restent à exécuter sur une machine avec ROM
  et GCC/MinGW. Voir §9.

### M2 — Composition du 2e écran (4 j)
- LUT alpha, suppression des initializer_list, fusion/découpe des passes,
  réutilisation de `seen`, option bandes parallèles.
- **Acceptation** : **diff pixel = 0** sur frames de référence (combat, champ,
  titre, page plein écran) ; temps dans `InsetOverlay` réduit de **≥ 50 %**
  (mesure directe, chrono temporaire) ; aucune régression de frame pacing.
- **État (2026-12-08)** : tranche arithmétique **livrée et prouvée**
  (`screen_layouts_math.h` + `tests/screen_layouts_math_test.cpp`, ctest
  vert) ; les initializer_list sont éliminés. Restent les pistes
  structurelles (d–f), qui demandent une mesure de `InsetOverlay` et donc un
  build avec ROM.

### M3 — Hooks chauds : mémoire, texte, écritures (6 j)
- F01 crénage (1 lecture/entrée, déroulé ×4, index optionnel),
  F02 tas (lectures groupées + micro-cache),
  F03 blit 4bpp (pointeurs de fenêtre, chemin lent conservé pour VRAM),
  F04 gardes d'écriture.
- **Acceptation** : état invité bit-identique ; temps propre de chaque hook en
  baisse mesurée ; aucune différence visuelle (fenêtre de texte, menus, cartes,
  brouillard, zoom).
- Découpage interne suggéré : M3a crénage+blit (visible dans les menus),
  M3b tas (visible aux transitions de scène), M3c gardes d'écriture.

### M4 — Alimentation des hooks par frame (2 j)
- F06 cache `MapBounds`, F07 sortie rapide de `HoverTabs`, mémoïsation des
  pointeurs de scène.
- **Acceptation** : comportement identique (hover d'onglets, pan de carte,
  clic sur la rangée de noms) ; symboles disparus du top-20.

### M5 — Temps de build et d'itération (2 j)
- `--jobs auto`, message cache compilateur, `--release` documenté pour les
  mesures, scan statique parallélisé par image (gain faible mais gratuit),
  vérification de la cascade `--preceding-dispatch`.
- **Acceptation** : build propre **≥ 30 %** plus rapide sur une machine
  ≥ 12 cœurs, **artefacts identiques** (hash des banques inchangés), pas de pic
  mémoire > RAM disponible.
- **État (2026-12-08)** : `--jobs` par défaut = `min(CPUs, 1 + RAM/1,6 Gio)`
  (livré, testé sur profils synthétiques : 2 Gio/4 cœurs → 2, 8 Gio/8 cœurs →
  3, 16 Gio/16 cœurs → 11, 64 Gio/32 cœurs → 32) ; avertissement explicite si
  aucun `sccache`/`ccache` n'est dans le PATH ; `--release` rappelé pour les
  campagnes de mesure. Restent le scan statique parallélisé, la cascade de
  `--preceding-dispatch`, et la mesure du gain, qui exige la ROM.

### M6 — Suites framework (taille variable, dépôt `ndsrecomp`)
- Confirmer le Tier-3 à zéro sur DQ9 ; examiner `cache_slow_*` ; LTO **scopé**
  au runner avec clang ; attaquer les items 11 (scheduler), 13 (DMA/MMIO),
  19 (GPU2D), 27 (layout du code) du burndown.
- **Acceptation** : portes du framework (états invités identiques, tests
  unitaires), gain mesuré ≥ 5 % pour être retenu, sinon rejet documenté.

### M7 — Asynchrone / I/O (3 j)
- État de sauvegarde : capture cohérente puis compression/écriture hors du
  thread de jeu (item 25 du framework).
- WFC : génération du fichier DQVC mise en cache par jour (si M0 montre un coût).
- Vérifier netplay/chat (déjà sur leurs threads).
- **Acceptation** : sauvegarde sans à-coup visible ; latence réseau inchangée ;
  comportement Wiimmfi/WFC authentique préservé.

### M8 — Consolidation & garde-fous (1 j)
- Ré-exécuter M0 et comparer ; consigner les rejets ; vérifier qu'aucun hook
  n'a été supprimé au profit d'un raccourci (règle du dépôt : pas de HLE
  porteur, pas d'interpréteur sur le chemin chaud).

**Jalon global** : après M1+M2+M3, viser **≥ 15 %** de temps CPU d'émulation en
moins et **≥ 1 ms** de présentation en moins en combat, à état invité identique.
Tout gain non mesuré reste une hypothèse et ne doit pas être annoncé.

---

## 6. Protocole de mesure (à réutiliser tel quel)

1. **Hôte calme** : aucun compilateur, aucun runner, aucun jeu tiers ; vérifier
   avant/après chaque leg. Un écart médiane/minimum important = contamination.
2. **A/B interleavés**, 5 legs par côté, côté leader alterné ; reporter médiane
   **et** minimum par phase.
3. **Même répertoire de build**, même binaire de banques, seules les options
   testées diffèrent.
4. **Checkpoints d'état invité** : les deux fichiers de registres, registres de
   mode, compteurs d'événements, 0 pixel différent sur les deux écrans.
5. **Profil** : JSONL du framework (`performance-*.jsonl`), top-N par symbole ;
   compteurs `dispatch_stats` (dispatch, cache_hit, cache_slow_*, Tier 3).
6. **Budget** : une paire A/B par candidat retenu, pas de matrice ; conforme à
   `ext/ndsrecomp/AGENTS.md`.

### Mise en œuvre (`tools/perf_dq9.py`)

```bash
# baseline du titre (aucune sauvegarde, aucune entrée requise)
python3 tools/perf_dq9.py --route title --out perf/title --legs 3

# route enregistrée (actions JSON au format scenarios/*.json du framework)
python3 tools/perf_dq9.py --route actions --actions scenarios/field.json \
    --out perf/field --legs 3

# A/B interleavé A/B/B/A sur deux binaires
python3 tools/perf_dq9.py --route title --out perf/ab-pgo --legs 5 \
    --executable ./DQ9Recompiled --ab ./DQ9Recompiled.pgo

# avec la timeline JSONL du framework (coûte du temps hôte)
python3 tools/perf_dq9.py --route title --out perf/prof --diagnostics
```

### PGO en trois passes (`--pgo`)

```bash
# 1. instrumenter le runner (même répertoire de build pour les trois passes)
python3 scripts/build.py --pgo generate
# 2. entraîner : jouer la route (aucun code instrumenté côté banques)
python3 tools/perf_dq9.py --route title --out perf/train --legs 1
#    (fermer le runner proprement : un process tué n'écrit pas de .gcda)
# 3. optimiser : seules les TU du runner sont recompilées
python3 scripts/build.py --pgo use
```

Le profil vit à côté des objets : ne pas changer de répertoire de build entre
les passes, et ne pas activer de cache compilateur (`--pgo` force
`NDSRECOMP_COMPILER_CACHE=OFF`).

Comportement :

- chaque leg est un **processus neuf** (`--no-save`, `--no-update-check`),
  port de debug distinct, logs et rapport dans `--out` ;
- les phases sont ancrées sur les **VBlanks invités**, jamais sur le temps
  hôte ;
- l'hôte est vérifié (`/proc/loadavg`) et un hôte occupé fait échouer le run
  sans `--allow-busy-host` ;
- en A/B, l'état invité de fin (compteurs de VBlank, digests des deux écrans)
  est comparé leg par leg : une différence sort en **code 2** au lieu de
  publier un faux gain ;
- code de sortie 0 = mesure exploitable, 1 = erreur d'environnement,
  2 = A/B non comparable.

## 7. Risques et garde-fous

- **Sémantique invitée** : tout hook doit laisser les registres et NZCV exactement
  comme le code d'origine (`on_true = "return"`). Toute optimisation de F01–F03
  doit préserver cette propriété et être validée par état identique.
- **Pas de HLE porteur** ni d'interpréteur sur le chemin chaud (règles
  `PRINCIPLES.md`/`CLAUDE.md` du framework).
- **Wiimmfi/WFC** : ne pas modifier l'ordonnancement observable du bus, des IRQ
  ou du Wi-Fi pour gagner du temps.
- **60 FPS** : ne pas changer la cadence de jeu perçue (F17) sans validation
  explicite.
- **Rejets déjà acquis** (F15) : ne pas rouvrir sans nouvelle preuve.

---

## 8. Annexes

### Hooks les plus chauds (sites de `config/hooks/*.toml`)

| Hook | Fichier | Fréquence | Constat |
|---|---|---|---|
| `Dq9HeapBlockLookup` | `frame_rate.cpp:225` | chaque alloc/free | F02 |
| `Dq9KerningLookup` | `frame_rate.cpp:258` | chaque paire de glyphes, chaque passe | F01 |
| `Dq9Blit4bpp` | `frame_rate.cpp:299` | chaque glyphe, jusqu'à 5× (contour) | F03 |
| `Dq9GxFifoSend` | `frame_rate.cpp:378` | chaque display list 3D | déjà natif |
| `Dq9GeBufferCommand` | `frame_rate.cpp:430` | chaque commande géométrique | déjà natif |
| `Dq9BoxTestWait` | `frame_rate.cpp:465` | ~2500 polls/frame en ville | déjà natif |
| `Dq9CameraDistanceFog` | `camera_zoom.cpp:301` | chaque frame si zoom ≠ 100 % | F04 |
| `Dq9TopScreenClick` | `mouse_menus.cpp:730` | chaque frame de champ | F07 |
| `Dq9TopMapPan` | `mouse_menus.cpp:857` | chaque frame de carte | F06 |

### Tests

```bash
# équivalence exacte de l'arithmétique de composition (sans ROM, sans banques)
cmake -S . -B build/cfg -G Ninja && cmake --build build/cfg --target dq9_layout_math_test
ctest --test-dir build/cfg -R dq9_layout_math --output-on-failure

# harnais de mesure : validité des legs, porte A/B, agrégats, hôte occupé
python3 -m unittest discover -s tests -p 'test_*.py'
```

### Références internes

- `ext/ndsrecomp/docs/host_optimization_strategy.md` — attribution par symbole,
  leviers A (ABI), B (dispatch), C (compilation), et journal des rejets.
- `ext/ndsrecomp/docs/pgo_release_pipeline.md` — pipeline PGO, résultat mesuré.
- `ext/ndsrecomp/docs/subsystem-performance-burndown.md` — inventaire 01–28 des
  chantiers framework (dont 11 scheduler, 13 DMA/MMIO, 19 GPU2D, 25 save-state).
- `ext/ndsrecomp/docs/BUILD_PERFORMANCE.md` — pools de compilation et pic
  mémoire.
- `ext/ndsrecomp/recompiler/armv4t/runtime_arm.h:316-419` — accès bus inline,
  provenance d'écriture, publication code-store.

## 9. Journal d'avancement

| Milestone | État | Preuve |
|---|---|---|
| M0 instrumentation | **outillage livré et couvert par des tests, baseline bloquée** | `tools/perf_dq9.py` : `py_compile`, `--help`, auto-test des agrégats/`delta`/contrôle d'état ; import du harnais framework OK. Corrigé : un leg n'est plus invalidé par le SIGTERM que le harnais envoie lui-même (validité échantillonnée avant `terminate`, vérifiée avec un processus factice : terminaison propre → valide, sortie en cours de leg → invalide). La baseline exige la ROM YDQP. |
| M1 PGO | **outillage livré, mesure bloquée** | `scripts/build.py --pgo generate|use` : flags vérifiés (argparse, refus clang, jeu de `-DNDS_PGO_*` conforme à `docs/pgo_release_pipeline.md`) ; les 3 passes et le A/B exigent ROM + GCC/MinGW. |
| M2 composition 2e écran | **tranche arithmétique livrée** | `src/hooks/screen_layouts_math.h` + `tests/screen_layouts_math_test.cpp` ; `ctest -R dq9_layout_math` passe (égalité bit à bit sur tout l'espace d'entrée, 1,5 s) ; `screen_layouts.cpp` compile (`-fsyntax-only`). Pistes structurelles d–f en attente de mesure. |
| M3 hooks chauds | **partiel livré** | F01 crénage : lecture 32 bits par entrée alignée + déroulé ×4 ; F02 tas : lectures groupées + micro-cache direct + mémoïsation des littéraux ; F03 blit 4bpp livré (fenêtre de destination résolue une fois par appel + test binaire `dq9_blit_4bpp` vert) ; F04 gardes d'écriture dans `camera_zoom.cpp`. `-fsyntax-only` passe sur `frame_rate.cpp` et `camera_zoom.cpp` ; gain non mesuré (exige la ROM). |
| M4 hooks par frame | **livré (code)** | F06 bornes de carte mémorisées par clé de 8 mots, F07 sortie rapide de `HoverTabs` + `std::bit_cast`. `-fsyntax-only` passe sur `mouse_menus.cpp` ; comportement à vérifier en jeu (survol des onglets, pan de carte). |
| M5 build/itération | **partiel livré** | `--jobs auto` (heuristique RAM, profils vérifiés), avertissement cache compilateur, `--release` documenté. Gain non mesuré (exige la ROM) ; scan parallélisé et cascade `--preceding-dispatch` restants. |
| M6 framework | non commencé | — |
| M7 asynchrone/I-O | non commencé | — |
| M8 consolidation | non commencé | — |
