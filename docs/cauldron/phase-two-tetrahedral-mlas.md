# Phase 2 expérimentale — RT-MLAS et cages tétraédriques

**Sur la RX 9070, le meilleur chemin avec poses indépendantes est la cage classique.** À 1 000 plantes en vue proche, elle ramène le GPU de **34,00 à 5,72 ms**. Ajouter un niveau MDLAS le fait remonter à **8,82 ms**. RT-MLAS apporte un gain de mémoire AS avec des poses répétées, mais aucun gain GPU face au meilleur chemin classique dans les douze cas mesurés. La campagne s’arrête à 1 000 plantes.

## Architecture et sources

Le papier AMD découpe hors ligne les triangles de repos aux frontières du tétraèdre et construit un mini-BLAS par morceau. Pour chaque tétraèdre, soit (B_0=[p_1-p_0,p_2-p_0,p_3-p_0]) et (B_t) sa base déformée. Le linéaire de la matrice d’instance est (L=B_tB_0^{-1}), sa translation (p_{0,t}-L p_{0,0}). Elle laisse le mini-BLAS en espace de repos et permet à Vulkan d’y intersecter le rayon transformé par l’inverse. Les matrices doivent rester inversibles. Les jonctions peuvent présenter des écarts de précision entre instances. Le papier distingue l’approche matérielle par transformations utilisée ici d’un parcours logiciel qui traite plus rigoureusement l’étanchéité. [Article de Gruen et al., §3–6](https://gpuopen.com/download/TetrahedralMeshes_AuthorsVersion.pdf)

Le prototype conserve 36 mini-BLAS pour toutes les plantes. Chaque pose calcule ses matrices à partir de 28 contrôles, puis reconstruit uniquement les niveaux d’instances. À plat, le TLAS contient (N 	imes 36) références. Avec un niveau MDLAS, le TLAS contient (N) références. Chaque pose distincte possède un MDLAS de 36 références. Avec (N) poses uniques, le travail de mise à jour des instances de partitions subsiste dans les MDLAS. Avec dix poses répétées, seuls dix MDLAS contiennent ces transformations. Le classique conventionnel bénéficie lui aussi du partage de dix poses, avec dix BLAS dynamiques.

AMD combine également cages et MDLAS sur RX 9070 XT dans une scène végétale à échelle supérieure. Sa présentation décrit un regroupement, des LOD et des mises à jour différenciées. L’article Vulkan distingue le gain de construction et de mémoire du coût additionnel pendant le dispatch RT. La démo des pendules est un exemple de composants rigides. Le dépôt MIT du Playground fournit le parcours et la construction MDLAS réutilisés ici. Aucune implémentation officielle réutilisable des cages en Vulkan n’a été trouvée dans les sources consultées. AMD annonce des exemples DXR et une bibliothèque C++. Le prototype réimplémente le découpage et les matrices, tout en réutilisant le code Vulkan de l’exemple. [Présentation AMD GPC 2026, diapositives 9–13 et 28–32](https://gpuopen.com/download/GPC2026_Ray_Tracing_Large_Dynamic_Game_Worlds_on_AMD_GPUs.pdf) · [Article AMD sur RT-MLAS](https://gpuopen.com/learn/amd-rt-mlas-vulkan/) · [Dépôt AMD](https://github.com/GPUOpen-LibrariesAndSDKs/AccelerationStructurePlayground) · [Sources annoncées par AMD](https://gpuopen.com/learn/ray-tracing-massive-amounts-animated-geometry/) · [Spécification Vulkan](https://docs.vulkan.org/refpages/latest/refpages/source/VK_AMDX_multi_level_acceleration_structure.html)

## Protocole

RX 9070 avec Adrenalin expérimental **26.20.25.01 LLPC**, Windows **32.0.32025.1005**, rendu hors écran **3840 × 2160 natif**. Rayons primaires et ombres, sans réflexions, FSR, Frame Generation ni VSync. Chaque cellule correspond à deux processus, en ordres inversés, avec 12 trames de chauffe et 24 mesurées à pas fixe de 1/60 s. Le banc exige le nombre attendu de MDLAS et vérifie les comptes BLAS et TLAS.

Les quatre modes partagent les mêmes triangles indexés après découpage et les mêmes poses. Le chemin conventionnel optimisé déforme les sommets sur GPU, utilise un BLAS par pose distincte et refit ce BLAS. L’encapsulation MDLAS conventionnelle à un seul BLAS sert de contrôle. Pour la décision, les deux chemins classiques sont en concurrence. Le prototype utilise une espèce de plante répétée, des feuilles opaques, une caméra fixe par scénario et aucune sélection de LOD. Le découpage augmente le maillage commun de 7 936 à 12 090 triangles par plante. Les chiffres d’économie face au skinning valent pour ces maillages appariés. Un maillage conventionnel conservant le découpage d’origine pourrait réduire le coût du skinning et du BLAS, avec une géométrie légèrement différente à la frontière des cellules.

Le banc utilise la même scène animée en chemin classique et MDLAS. Une limite de 1 024 descripteurs de matrices de joints bloquait les 1 000 poses indépendantes à deux slots de trame. Le patch la porte à 2 048. Le contrôle visuel a aussi détecté un repli absent pour les normales géométriques des maillages skinnés sans normales fournies. Les résultats ci-dessous emploient le binaire corrigé pour les deux paliers.

## Temps GPU global

Moyenne des deux médianes de processus, en millisecondes.

| Plantes | Vue | Poses | Classique conventionnel | MDLAS conventionnel | Cages classiques | Cages MDLAS |
|---:|---|---|---:|---:|---:|---:|
| 100 | Proche | Indépendantes | 10,367 | 12,764 | 4,996 | 7,181 |
| 100 | Proche | Répétées | 4,978 | 7,427 | 4,983 | 7,143 |
| 100 | Éloignée | Indépendantes | 6,270 | 6,456 | 0,787 | 0,892 |
| 100 | Éloignée | Répétées | 1,216 | 1,384 | 0,780 | 0,850 |
| 100 | Mixte | Indépendantes | 9,020 | 10,612 | 3,651 | 5,119 |
| 100 | Mixte | Répétées | 3,832 | 5,523 | 3,700 | 5,200 |
| 1 000 | Proche | Indépendantes | 34,003 | 36,830 | 5,718 | 8,817 |
| 1 000 | Proche | Répétées | 5,422 | 8,991 | 5,639 | 8,555 |
| 1 000 | Éloignée | Indépendantes | 31,800 | 33,023 | 1,413 | 2,122 |
| 1 000 | Éloignée | Répétées | 1,737 | 2,397 | 1,338 | 1,788 |
| 1 000 | Mixte | Indépendantes | 33,216 | 35,067 | 4,369 | 6,511 |
| 1 000 | Mixte | Répétées | 4,111 | 6,470 | 4,157 | 6,157 |

Sur les vues proches et mixtes à poses répétées, certaines différences entre les deux classiques sont du même ordre que la dispersion entre processus. Le chemin cages + MDLAS reste plus lent dans les deux ordres.

## Coûts à 1 000 plantes proches et indépendantes

| Mode | Dispatch RT GPU, ms | Déformation GPU, ms | Refit BLAS, ms | Build MDLAS, ms | Build TLAS, ms | CPU mur, ms | Pose CPU, ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| Classique conventionnel | 2,720 | 3,601 | 27,626 | 0 | 0,079 | 34,023 | 3,359 |
| MDLAS conventionnel | 4,553 | 3,686 | 28,364 | 0,105 | 0,080 | 36,899 | 3,185 |
| Cages classiques | 5,359 | 0 | — | 0 | 0,343 | 6,317 | 5,021 |
| Cages MDLAS | 8,293 | 0 | — | 0,330 | 0,157 | 8,784 | 5,035 |

L’ajout de MDLAS aux cages réduit le build TLAS de **0,186 ms** et ajoute **0,330 ms** de build MDLAS. Le dispatch RT monte de **2,934 ms**. Même économiser tout le build MDLAS mesuré laisserait un écart proche de **2,8 ms** sur le total GPU dans ce cas. Le dispatch est mesuré séparément de la déformation et des AS et inclut les shaders d’intersection et d’éclairage. Le temps matériel du parcours seul n’a pas été mesuré. Les intervalles GPU indépendants ne sont pas strictement additifs. Le compteur CPU mur inclut l’attente de file et le compteur de pose couvre l’évaluation CPU des animations et des matrices.

| Mode | Build initial BLAS / MDLAS / TLAS, ms | AS résultat, Mio | Scratch AS, Mio | Mémoire locale estimée, Mio |
|---|---:|---:|---:|---:|
| Classique conventionnel | 445,630 / 0 / 0,173 | 1 366,21 | 1 344,23 | 3 160,05 |
| MDLAS conventionnel | 456,468 / 0,352 / 0,142 | 1 370,79 | 1 344,44 | 3 161,88 |
| Cages classiques | 9,509 / 0 / 0,385 | 10,75 | 4,16 | 212,05 |
| Cages MDLAS | 8,261 / 0,323 / 0,153 | 15,33 | 5,70 | 213,75 |

Le TLAS contient 36 000 entrées avec les cages classiques et 1 000 avec RT-MLAS. Avec 1 000 poses distinctes, les 1 000 MDLAS font croître la mémoire AS de **10,75 à 15,33 Mio**. Avec dix poses distinctes, les cages MDLAS réduisent cette même mémoire de **10,75 à 1,90 Mio** (−82 %). L’estimation de mémoire locale reste à 212 Mio sur les deux modes répétés. Elle provient du budget Vulkan après vidage de la file et ne représente ni un pic de VRAM ni une mesure physique isolée du processus. Les builds TLAS/MDLAS sont des reconstructions. Le banc n’exerce aucune mise à jour en place de ces deux niveaux. Les mini-BLAS utilisent `PREFER_FAST_TRACE`, sans compaction supplémentaire.

La fenêtre principale mesure des refits BLAS. Un contrôle court supplémentaire englobant le rebuild périodique de la 64e trame donne une observation de **190,03 ms** en classique conventionnel et **189,87 ms** avec MDLAS conventionnel à 1 000 poses indépendantes. Les refits voisins prennent environ 27 ms. Ce contrôle confirme le coût du rebuild sur cette charge et reste distinct du tableau des séries courtes.

## Qualité et stabilité

Le champ de vent lisse théorique est approché par six couches de tétraèdres et par interpolation temporelle des contrôles. Sur 2 439 648 échantillons de sommets et centroïdes, l’écart de position atteint **14,84 mm RMS** et **44,54 mm au maximum**, pour une plante de 3,2 m. Le contrôle skinné reproduit l’approximation affine employée par les trois autres chemins afin d’isoler l’effet de la représentation et de la hiérarchie. Les positions animées sont continues sur les faces partagées en arithmétique exacte. Le prototype rejette les cellules inversées et dégénérées.

Les **144 captures 4K** couvrent trois instants, dont deux trames consécutives. Les deux chemins conventionnels donnent des pixels identiques. Pour les deux chemins à cages, l’écart spatial dépasse deux niveaux sur au plus **0,00138 %** des pixels par image. La différence entre les variations de deux trames consécutives dépasse ce seuil sur au plus **0,00236 %** des pixels. L’examen d’un recadrage proche confirme l’équivalence d’ensemble. Des écarts ponctuels aux arêtes restent possibles. Le protocole échantillonne la stabilité à court terme et ne couvre pas un mouvement de caméra ni un historique temporel long.

## Décision

Arrêt au palier 1 000. Sur le feuillage évalué, l’économie principale vient du remplacement des BLAS dynamiques par des mini-BLAS statiques. Avec un MDLAS par pose, la baisse du coût TLAS est insuffisante même dans le scénario distant. Les poses répétées donnent un avantage de mémoire AS à RT-MLAS, sans baisse mesurée de mémoire locale ni de temps GPU face au classique. La conclusion porte sur cette représentation, cette taille de cage et ce pilote. Les stratégies à LOD et mises à jour partitionnées de la démo AMD sont en dehors de cette expérience.
