# Revue « côté play » — frontend, présentation, Linux et Android

Branche : `speed-opt`. Date : 2026-12-09.
Complément de [`docs/speed-optimization.md`](speed-optimization.md), qui couvre le
thread d'émulation et les hooks. Ce document couvre le **thread frontend /
présentation**, les points de concurrence réels, et les opportunités
spécifiques à Linux et Android.

Périmètre : `ext/ndsrecomp/runner/src/` (frontend, GPU2D/3D, SPU, Wi-Fi,
netplay, Discord, mise à jour, second écran Android), `android/`, `src/hooks/`
côté présentation (`screen_layouts.cpp`), `scripts/build.py`.

---

## 0. Résumé

Le frontend est **mono-thread de présentation** : un thread d'émulation produit
les frames, un thread de présentation les compose et les publie. L'échange
d'état est lock-free (atomics `relaxed`, `title_settings.cpp`). Ce n'est pas une
source de contention, et il ne faut pas y toucher.

Trois constats ressortent :

1. **La concurrence existe déjà, mais elle est désactivée par défaut.** Le mode
   GPU2D threadé (`NDS_GPU2D_THREADED`) donne −15 % de temps de mur sur la route
   firmware à 4 cœurs et plus, mais **régresse sur 2 cœurs** (−14,7 %). Il est
   donc livré à 0 et aucune politique d'auto-activation n'existe. C'est le levier
   n°1 côté play, et il est purement une décision d'activation, pas de code.
2. **Le frontend scalaire n'utilise aucune instruction SIMD.** La composition du
   2e écran (`screen_layouts.cpp`) fait plusieurs passes pleine image par frame
   en C++ scalaire (min/max en `initializer_list`, divisions par pixel). Aucun
   NEON/SSE n'est utilisé nulle part dans le runner hors de xxhash.
3. **Linux et Android n'ont aucune gestion d'affinité ni de hint de performance
   côté hôte**, en dehors du hint Android API 33+. Le thread d'émulation n'est
   jamais épinglé, et sur les SoC big.LITTLE (Android) il peut atterrir sur un
   petit cœur sans que rien ne le remonte.

---

## 1. Carte des threads (ce qui tourne et où)

| Thread | Rôle | Fichier |
|---|---|---|
| Émulation (principal) | ARM9/ARM7, bus, GPU3D soft, scheduler, SPU, Wi-Fi modèle invité | `runtime_arm.cpp`, `scheduler.cpp` |
| Présentation | composition, upscale, UI, audio drain, perf governor | `frontend.cpp` |
| Producteur CPU | `NdsCpuRenderHandoff` (un thread, emprunt synchrone par le thread principal) | `cpu_render_handoff.cpp` |
| GPU2D workers | pool fixe, activé seulement si `NDS_GPU2D_THREADED=1` | `gpu2d.cpp` |
| GPU3D render | thread de rendu accéléré | `gpu3d.cpp` |
| Wi-Fi hôte | sockets, libslirp, getaddrinfo (seulement si `--network on`) | `wifi_net.cpp` |
| Discord | Rich Presence, 1×/s | `discord_rpc*.cpp` |
| Mise à jour | vérification + installation | `update/self_update.cpp` |
| Debug pump | TCP, safe points | `debug_server.cpp` |
| Live overlay | préparation + maintenance | `live_overlay.cpp` |
| Savestate | compression/écriture asynchrone (optionnelle) | `savestate.cpp` |
| Hôte profil | échantillonnage | `host_profile.cpp` |
| Journal | lecture | `log_file.cpp` |
| Android 2e écran | surface/touch via JNI, UI thread | `android_second_display.cpp` |

Points à retenir :

- Le SPU (`mix()`) tourne **sur le thread d'émulation**. Trois chemins de
  retour y empêchent un déplacement hors thread : bit one-shot lu par l'invité,
  SNDCAP qui écrit la RAM invitée (provenance de code), et `g_nds_active`
  écrasé temporairement par `bus_device_read/write32`. Coût ~2,4 %.
- Le modèle Wi-Fi invité tourne aussi sur le thread d'émulation. La partie hôte
  (sockets) est déjà hors thread. Coût ~1,3 %.
- L'état croisé émulation ↔ présentation passe par des atomics `relaxed` ;
  aucune mutex sur le chemin chaud. Ne pas « améliorer » cela.

---

## 2. Concurrency : ce qui est fait, ce qui manque

### 2.1 GPU2D threadé : livré, désactivé, sans politique

Le mécanisme est complet et exact (byte-lock validé). Le coût du latch avec le
mode désactivé est mesuré à +3,8 % du temps d'affichage. Le gain réel n'apparaît
qu'à 4 cœurs et plus. Ce qui manque :

- **Politique d'auto-activation.** Implémentée (P0) : activation automatique
  quand l'hôte expose au moins 4 gros cœurs (Linux et Android), détection des
  gros cœurs via `/sys/.../cpu_capacity` puis repli sur la fréquence max, puis
  sur le nombre de cœurs ; par défaut désactivé sur les hôtes à 2 cœurs.
  `NDS_GPU2D_THREADED=0/1` surcharge toujours la décision.
- **Détection big.LITTLE.** Sur Android, `hardware_concurrency()` compte les
  petits cœurs. Le seuil doit porter sur les **gros** cœurs, pas le total.
- **Balayage du nombre de workers.** Tout est mesuré à 1 worker. `NDS_GPU2D_WORKERS`
  va jusqu'à 16 et n'a pas été balayé.

### 2.2 GPU3D : déjà threadé, dépendant du backend

Le rendu 3D accéléré tourne sur son propre thread. Le chemin logiciel
(`NDS_3D_THREADED`) est optionnel. Rien à changer ici ; le coût est dans le
pacing (lire les lignes dans l'ordre).

### 2.3 SPU et Wi-Fi : différés pour des raisons documentées

Les deux sont explicitement différés (`device_work_parallelization.md` §2). Le
gain combiné est ~3,7 %, et le coût de redesign est élevé. Ne pas rouvrir sans
nouvelle preuve (règle M6 du plan).

### 2.4 Ce qui n'est pas threadé et pourrait l'être (sans risque invité)

- **Composition du 2e écran** (`screen_layouts.cpp`, `InsetOverlay`) : plusieurs
  passes pleine image par frame, toutes sur le thread de présentation. Les
  pistes structurelles d–f du plan (réutiliser `seen`, recalculer l'alpha selon
  la génération source, découper en bandes de lignes) sont encore ouvertes.
  La piste (f) — 2 à 4 bandes de lignes sur un worker — est un vrai gain
  latence sur les machines à plusieurs cœurs, sans synchronisation interne
  (buffers disjoints).
- **Sauvegarde** : la compression/écriture est déjà asynchrone
  (`std::async`), mais la capture cohérente de l'état se fait sur le thread de
  jeu. M7 du plan (non commencé) : capture cohérente puis compression/écriture
  hors thread. À valider : pas de à-coup visible.
- **Texture upscaling** : filtrage à la demande sur cache miss. Peut être
  anticipé/préchauffé, mais le gain est hypothétique.
- **WFC** : génération du fichier DQVC mise en cache par jour. Faible coût.

---

## 3. Linux : opportunités concrètes

### 3.1 Aucune affinité de thread

`grep sched_setaffinity` ne trouve rien. Le thread d'émulation et le thread de
présentation ne sont jamais épinglés. Sur un noyau avec plusieurs cœurs et un
gouverneur `powersave`, le thread peut migrer et perdre son cache L2/L3. Piste :

- Épingler le thread d'émulation sur un cœur physique (pas un frère SMT) au
  démarrage, configurable (`--cpu-affinity` ou détection).
- Sur les machines à 4 cœurs et plus, épingler le worker GPU2D sur un autre
  cœur physique pour que le gain de §2.1 tienne.

Risque : faible. Gain : hypothèse 1–3 % de p99, surtout sur les petits portables.

### 3.2 Pas de hint de performance côté hôte

Android a `APerformanceHint` (API 33+) ; Linux n'a rien d'équivalent. Le
gouverneur de performance du runner (`perf_governor.cpp`) baisse la résolution
3D quand le budget est dépassé, mais il ne demande rien au noyau. Piste :

- Écrire dans `/sys/devices/system/cpu/cpu*/cpufreq/scaling_governor` est trop
  intrusif (droits root). Alternative : `sched_setattr` avec `SCHED_FIFO` est
  hors de question (droits, starvation).
- Utilisable sans root : `prctl(PR_SET_THP_DISABLE, ...)` non ; `madvise` pour
  les gros buffers ; `setpriority(PRIO_PROCESS, 0, -10)` (nice négatif) demande
  `CAP_SYS_NICE` mais fonctionne souvent sur les sessions desktop.
- Mesurer d'abord : le gain est inconnu. À étiqueter *hypothèse*.

### 3.3 SIMD absent

Aucun usage de SSE/AVX/NEON dans le runner (hors xxhash). Les passes de
composition (`SeeThrough`, `OutsideFrames`, `ClearedHoles`) font du `std::min`
sur 3 canaux par pixel. Une version SIMD (4 pixels à la fois) est mécanique
mais demande la preuve bit-à-bit (le test `dq9_layout_math` couvre déjà
l'arithmétique). Gain hypothèse 2–4× sur ces passes, soit 0,3–1,5 ms/frame en
combat.

### 3.4 Build / itération

Déjà couvert par M5 (jobs auto, cache compilateur). Reste le scan statique
parallélisé et la cascade `--preceding-dispatch` (non commencés). Pas de
changement côté play.

---

## 4. Android : opportunités concrètes

### 4.1 Big.LITTLE et placement des threads

`host_info.cpp` utilise `hardware_concurrency()` qui compte tous les cœurs.
Sur un SoC 1+3+4, le thread d'émulation peut être placé sur un petit cœur par
le scheduler Android. Piste :

- Détecter les gros cœurs (lire `/sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq`
  ou `capacity` dans `cpu_capacity`), et épingler le thread d'émulation sur le
  cœur de plus grande capacité.
- Le `APerformanceHint` (API 33+) existe déjà (`android_perf_hint.cpp`) mais ne
  fait que remonter la charge ; il ne force pas le placement. Complémenter par
  une affinité initiale.

### 4.2 JNI par événement tactile

`native_touch` est appelé pour chaque événement tactile du 2e écran, avec un
lock mutex à chaque fois. Sur un écran tactile rapide, cela génère des milliers
d'appels JNI par seconde. Piste : coalescer les événements (ne garder que le
dernier MOVE) côté Java avant l'appel JNI. Gain faible mais réel sur les
appareils à écran tactile sensible.

### 4.3 Second écran : attente bloquante côté UI

`native_surface` attend jusqu'à 1 s que le thread de rendu lâche l'ancienne
surface. C'est un garde-fou correct, mais la valeur est arbitraire. Piste :
réduire à 250 ms avec repli (le rendu reprendra de toute façon au prochain
frame). Risque : faible si le garde-fou reste.

### 4.4 Thermique et perf governor

Le perf governor baisse la résolution 3D sous charge, mais il n'écoute pas les
événements thermiques Android (`PowerManager` / `ThermalStatusListener`, API 30+).
Sur un téléphone qui chauffe, le governor OS baisse les fréquences sans que le
runner ne sache pourquoi son frame budget explose. Piste : enregistrer un
listener thermique et forcer le passage en stage 1 (ou stage 0) avant que le
budget ne soit dépassé. Évite les à-coups.

### 4.5 Audio

Le drain audio pace le frame. Sur Android, la latence audio (`AAudio`/`Oboe`)
peut être plus élevée qu'attendu ; le runner utilise SDL3 audio. Piste :
vérifier que SDL3 sélectionne bien `AAudio` (bas latence) et pas `OpenSL ES`
sur les appareils récents. Pas de changement de code si c'est le cas ; à
vérifier dans les logs.

### 4.6 Pas de build 32 bits ni x86

`abiFilters` ne contient que `arm64-v8a`. C'est un choix délibéré (perf). Rien
à faire.

### 4.7 Mise à jour / installation

Le self-updater utilise le package installer Android. Hors périmètre perf.

---

## 5. Ce qui est explicitement hors périmètre (ne pas rouvrir)

- ARM9/ARM7 threading (directive : ordonnancement mémoire partagé
  irréconciliable avec les portes bit-exactes).
- SPU hors thread (3 chemins de retour documentés).
- Wi-Fi modèle invité hors thread (cycle-couplé).
- Composition adaptative / `prepare_direct_frame` hors thread d'émulation
  (frontières de frame, renderer quiescent).
- `-O3` sur les banques générées (rejeté, build non terminé).
- LTO global du runner (archive 663 Mo, pas de binaire lié).
- Cache exact des deadlines du scheduler (+2,21 % CPU, rejeté).

---

## 6. Risques et garde-fous

- Toute modification de la présentation doit rester **bit-identique** sur frames
  de référence (combat, champ, titre, page plein écran). Le harnais
  `NDS_FRAME_HASH=1` et `probe_machinery_bytelock.py` existent pour cela.
- Le mode GPU2D threadé doit rester **default-off** tant qu'aucune politique
  d'auto-activation mesurée n'existe : régression sur 2 cœurs.
- Les gardes « écrire seulement si différent » (F04) ne doivent pas masquer un
  changement d'état réel : comparer la valeur *avant* écriture, pas après.
- Sur Android, ne jamais bloquer le thread UI plus de ~16 ms (sinon ANR).
  Les attentes côté JNI sont déjà bornées (1 s max pour la surface).

---

## 7. Proposition de jalons côté play

| Jalon | Contenu | Gain attendu | Effort |
|---|---|---|---|
| P0 | Politique d'auto-activation GPU2D threadé par cœurs gros (Linux + Android), avec seuil mesuré | −15 % mur sur ≥4 cœurs, 0 sur 2 | 1–2 j |
| P1 | Affinité thread d'émulation sur Linux (et gros cœur sur Android) | hypothèse 1–3 % p99 | 1 j |
| P2 | SIMD des passes de composition (`SeeThrough`, `OutsideFrames`) avec preuve bit-à-bit | hypothèse 0,3–1,5 ms/frame combat | 3–5 j |
| P3 | Bandes parallèles de composition (piste f), worker | latence masquée sur ≥4 cœurs | 2–3 j |
| P4 | Listener thermique Android → perf governor anticipé | moins d'à-coups sur téléphone chaud | 1–2 j |
| P5 | M7 : sauvegarde asynchrone complète (capture cohérente hors thread) | pas d'à-coup visible | 2–3 j |

P0 est le plus rentable et le moins risqué : c'est de l'activation, pas du code
nouveau. P1 et P4 sont spécifiques plateforme. P2/P3 touchent la présentation
et exigent la preuve bit-à-bit.

---

## 8. Ce qui a été vérifié ici

- Aucune affinité de thread n'existe dans le code (`grep sched_setaffinity`,
  `pthread_setaffinity_np`, `SetThreadAffinityMask` : aucun résultat).
- Aucun usage SIMD dans le runner hors de xxhash et des en-têtes Vulkan.
- `NDS_GPU2D_THREADED` est à 0 par défaut ; la politique d'activation n'existe
  pas.
- `cpu_cores_physical` sur non-Windows = `sysconf(_SC_NPROCESSORS_ONLN)` (cœurs
  logiques, pas physiques) : la détection big.LITTLE est impossible avec cette
  valeur seule.
- Les tests existants (`dq9_layout_math`, `dq9_blit_4bpp`) passent toujours.

Ce document est une investigation : aucun changement de code n'a été fait. Les
gains sont des hypothèses à valider par la mesure (M0) sur une machine avec ROM.
