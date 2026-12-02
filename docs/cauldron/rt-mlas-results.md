# RT-MLAS Vulkan sur RX 9070

Le profil Vulkan **`classic-refit`** est retenu en option. Sur les séries de 600 trames, la passe BLAS skinnée baisse d'environ **0,20 ms** et la trame GPU médiane gagne **0,534 ms** à l'aller et **0,157 ms** au retour face à `classic`. Aucun pixel des deux captures ne dépasse deux niveaux RGB. Le mode par défaut reste `classic`, car la validation longue porte sur un seul quartier et une trajectoire.

Le prototype **`hybrid-refit`** réduit les résultats d'accélération TLAS + MDLAS de **41,0 %** sur les deux séries et gagne **0,247 ms** et **0,184 ms** face au `classic` d'origine. Face à `classic-refit`, il perd **0,287 ms** à l'aller et gagne **0,027 ms** au retour. Ces écarts ne confirment pas de gain GPU attribuable au RT-MLAS. Le prototype est archivé dans les preuves, sans intégration au moteur. Les variantes natives et hybrides historiques restent disponibles pour comparaison.

Le profil retenu emploie le refit du BLAS skinné et la préférence Vulkan `PREFER_FAST_TRACE` pour le TLAS. Après retrait des variantes, la version intégrée a été recompilée et vérifiée sur une comparaison 4K de 60 trames. Le test du workflow couvre le verrou, la récupération après interruption, les reprises et l'invalidation du cache. Le comparateur a également rejeté des cas dont la VSync ou la trame terminale différait.

## Environnement et protocole

Le package AMD signé **26.20.25.01 LLPC** (Windows **32.0.32025.1005**) a remplacé le 26.11.2 sur la RX 9070. Le 26.11.2 n'exposait pas l'extension. Après sélection du package et isolation de son pilote Vulkan pour les processus du banc, Vulkan rapporte la version interne **2.0.421** et `VK_AMDX_multi_level_acceleration_structure` révision 1. Les compteurs de Cauldron confirment les instances MDLAS effectives. [Notes AMD du pilote](https://www.amd.com/en/resources/support-articles/release-notes/RN-RAD-WIN-26-20-25-01-EXPANDED-VLK-SUPPORT.html)

Quartier humide HSR et Cesium Man, caméra DistrictCamera en mouvement à pas fixe, 3840 × 2160 en rendu et en affichage, FSR, Frame Generation et VSync désactivés. Chaque cas conserve le Classifier huit taps, 16 rayons initiaux, le voisinage de trois pixels, la garde de deux tuiles, 40 rayons secondaires et le HSR adaptatif avec échantillonnage animé. Les captures PNG sont appariées aux trames de simulation 93, 153 ou 633 selon la durée. Le seuil est de 0,10 % des pixels dont un canal s'écarte de plus de deux niveaux RGB.

Les temps GPU de trame et de passe sont des médianes. Les i/s utilisent la moyenne des intervalles de trame et le 1 % low la moyenne des intervalles du centile le plus lent. La mémoire AS est la somme du résultat TLAS réservé et des résultats MDLAS mis en cache. Ce total exclut les BLAS, les entrées de construction et le scratch. La VRAM vient du budget local Vulkan pendant le rendu et varie d'un lancement à l'autre.

## Identification du surcoût

Sur la série nominale de 120 trames, le natif et l'ancien hybride augmentent la médiane de la passe d'éclairage RT alors que le coût de construction du TLAS baisse. Pour l'ancien hybride, l'éclairage passe de 25,82 à 28,27 ms et le TLAS de 0,15 à 0,12 ms. Le HSR passe de 3,01 à 3,38 ms. La sélection CPU augmente également mais les écarts GPU se concentrent dans les passes de requêtes. Le natif atteint le plafond de 256 signatures, ce qui explique une partie de sa mémoire persistante et les BLAS directs résiduels. Le natif de Cauldron utilise les MDLAS pour les groupes compatibles et conserve des feuilles BLAS, notamment pour le skinning.

L'ancien hybride permet à une signature répétée au moins 32 fois de contourner le filtre de distance. À 60 trames en ordre inverse, augmenter le seuil de proximité de 30 à 92 unités ramène l'éclairage de 30,33 à 26,35 ms, proche du classique à 26,36 ms. Le nombre d'instances MDLAS observé passe de 198 à 95. La variation contrôlée pointe vers le coût des descentes dans les groupes exposés aux rayons. Le suivi de niveaux supplémentaires est inhérent au RT-MLAS et documenté par AMD. Le chevauchement de bornes et les descentes sans intersection utile restent des hypothèses. Les timestamps comprennent tout le dispatch. Aucun compteur matériel n'a isolé le parcours ou les défauts de cache. [Analyse AMD GPUOpen](https://gpuopen.com/learn/amd-rt-mlas-vulkan/)

Le résultat historique **16,568 → 20,957 ms**, consigné dans `docs/cauldron/workflow-validation.md`, comparait deux profils d'ombres dans le même mode hybride, avec la même disposition aux points journalisés et zéro construction MDLAS mesurée. L'éclairage passait de 12,714 à 14,275 ms, le BLAS de 0,241 à 0,365 ms et le TLAS de 0,126 à 0,194 ms. La médiane CPU passait de 16,852 à 24,898 ms. La hausse de plusieurs passes empêche d'attribuer l'intégralité de la régression au MDLAS. La comparaison appariée de 120 trames ci-dessous isole le changement de disposition.

## Variantes évaluées

Les prototypes hybrides mesurent les bornes des surfaces opaques d'un groupe, écartent les groupes clairsemés et maintiennent les BLAS skinnés en accès direct. Ils exigent une signature répétée au moins huit fois, puis évaluent la distance caméra aux bornes et la surface projetée par feuille TLAS supprimée. Le seuil d'entrée est de 30, 60 ou 92 unités avec hystérésis. L'estimation géométrique est confrontée aux temps GPU mesurés. Les caches réutilisent les signatures rigides exactes. Les variantes de distance partagent aussi un buffer d'instances et un scratch de construction MDLAS sous barrières Vulkan. La variante refit met à jour les BLAS skinnés en place, avec une reconstruction toutes les 60 utilisations. [Règles Vulkan de mise à jour des AS](https://docs.vulkan.org/spec/latest/chapters/accelstructures.html#acceleration-structure-update-rules)

## Reproduction

Utiliser le runner Vulkan de Cauldron avec le bridge Classifier huit taps, le quartier HSR et Cesium Man, puis `-Modes adaptive-screen -CombinedShadows -AnimateSamples -Layouts classic,classic-refit -Frames 600`. Relancer dans un dossier distinct avec `-Reverse`. Fournir le manifeste ICD et sa DLL à `-CacheInput` en cas de sélection explicite du pilote. Le rapport utilise `report_hsr_study.py --compare-layouts`. Les réglages autres que la disposition doivent correspondre intégralement, avec des trames terminales alignées. Les preuves incluent les captures, les JSON par trame et le diff expérimental basé sur `fe181ff` pour reproduire les variantes écartées.

## Résultats

### Contrôle initial · 60 trames · ordre aller

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 33,965 | 28,76 | 23,26 | 0,235 | 0,140 | 26,422 | 2,947 | 2,107 | 2362,6 / 2396,6 | 0,00000 % |
| native | 35,934 | 26,82 | 20,11 | 0,238 | 0,111 | 27,868 | 3,680 | 1,926 | 2195,3 / 2211,2 | 0,00017 % |
| adaptive | 37,725 | 25,55 | 19,79 | 0,239 | 0,134 | 29,991 | 3,137 | 1,008 | 2191,4 / 2191,8 | 0,00002 % |

### Mesure principale · 120 trames · ordre aller

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 33,408 | 30,18 | 23,53 | 0,242 | 0,149 | 25,815 | 3,010 | 2,107 | 2426,4 / 2470,8 | 0,00000 % |
| native | 35,305 | 28,28 | 20,72 | 0,244 | 0,105 | 26,808 | 3,858 | 1,926 | 2462,1 / 2500,8 | 0,00064 % |
| adaptive | 36,360 | 27,48 | 20,00 | 0,249 | 0,125 | 28,265 | 3,377 | 1,008 | 2215,7 / 2226,2 | 0,00013 % |
| classic-trace | 33,256 | 29,83 | 21,01 | 0,240 | 0,154 | 25,808 | 3,030 | 2,107 | 2207,2 / 2230,7 | 0,00000 % |
| adaptive-trace | 36,165 | 27,60 | 20,35 | 0,246 | 0,129 | 28,303 | 3,190 | 1,008 | 2378,3 / 2414,1 | 0,00013 % |
| hybrid-optimized | 36,394 | 27,77 | 18,15 | 0,243 | 0,131 | 28,550 | 3,176 | 0,730 | 2431,1 / 2471,3 | 0,00005 % |

### Seuils de distance · 60 trames · ordre inverse

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 33,683 | 28,20 | 21,63 | 0,234 | 0,157 | 26,357 | 2,942 | 2,107 | 2378,4 / 2449,9 | 0,00000 % |
| hybrid-optimized | 37,706 | 25,47 | 18,04 | 0,243 | 0,131 | 30,333 | 3,025 | 0,730 | 2368,0 / 2452,1 | 0,00002 % |
| hybrid-far | 35,704 | 26,84 | 20,05 | 0,231 | 0,122 | 27,939 | 3,024 | 1,255 | 2197,3 / 2199,6 | 0,00002 % |
| hybrid-farthest | 34,013 | 28,43 | 21,92 | 0,237 | 0,136 | 26,347 | 2,937 | 1,243 | 2405,4 / 2476,8 | 0,00000 % |

### Contrôle de la meilleure sélection · 120 trames

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 33,071 | 29,87 | 21,36 | 0,240 | 0,145 | 25,644 | 3,115 | 2,107 | 2215,8 / 2245,9 | 0,00000 % |
| classic-trace | 33,261 | 29,77 | 21,69 | 0,242 | 0,153 | 25,861 | 2,989 | 2,107 | 2228,7 / 2243,7 | 0,00000 % |
| hybrid-farthest | 33,269 | 29,97 | 21,67 | 0,242 | 0,139 | 25,626 | 3,019 | 1,243 | 2242,1 / 2271,4 | 0,00001 % |

### Mise à jour des BLAS skinnés · 60 trames

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 34,042 | 27,99 | 21,51 | 0,230 | 0,140 | 26,399 | 2,943 | 2,107 | 2357,9 / 2455,3 | 0,00000 % |
| classic-refit | 33,642 | 28,40 | 23,13 | 0,036 | 0,140 | 26,399 | 2,983 | 2,107 | 2448,9 / 2459,9 | 0,00000 % |
| hybrid-farthest | 34,045 | 28,48 | 20,85 | 0,237 | 0,134 | 26,496 | 2,938 | 1,243 | 2209,9 / 2250,8 | 0,00000 % |
| hybrid-refit | 33,982 | 28,48 | 21,19 | 0,040 | 0,137 | 26,539 | 2,954 | 1,237 | 2201,4 / 2206,9 | 0,00000 % |

### 600 trames · classique, classique avec refit, hybride avec refit

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 31,519 | 31,37 | 22,69 | 0,242 | 0,154 | 22,380 | 3,100 | 2,107 | 2283,6 / 2378,2 | 0,00000 % |
| classic-refit | 30,986 | 31,80 | 22,93 | 0,028 | 0,155 | 22,476 | 3,116 | 2,107 | 2493,4 / 2499,9 | 0,00000 % |
| hybrid-refit | 31,272 | 31,61 | 22,68 | 0,028 | 0,140 | 22,430 | 3,112 | 1,243 | 2440,9 / 2440,9 | 0,00008 % |

### 600 trames · hybride avec refit, classique avec refit, classique

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 31,448 | 31,35 | 22,93 | 0,243 | 0,157 | 22,352 | 3,072 | 2,107 | 2280,4 / 2367,4 | 0,00000 % |
| classic-refit | 31,291 | 31,58 | 22,66 | 0,028 | 0,157 | 22,432 | 3,111 | 2,107 | 2298,3 / 2361,4 | 0,00000 % |
| hybrid-refit | 31,264 | 31,56 | 23,13 | 0,028 | 0,140 | 22,410 | 3,108 | 1,243 | 2304,9 / 2364,6 | 0,00008 % |

### Contrôle du binaire intégré · 60 trames

| Mode | GPU, ms | i/s | 1 % low | BLAS, ms | TLAS, ms | Éclairage RT, ms | HSR, ms | TLAS + MDLAS, Mio | VRAM méd./max., Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic | 33,950 | 28,65 | 23,13 | 0,233 | 0,142 | 26,363 | 2,941 | 2,107 | 2425,4 / 2463,3 | 0,00000 % |
| classic-refit | 33,704 | 28,21 | 22,06 | 0,037 | 0,151 | 26,427 | 2,982 | 2,107 | 2376,8 / 2423,3 | 0,00000 % |

Trames mesurées avec construction MDLAS. Aller (classic 0, classic-refit 0, hybrid-refit 0). Retour (classic 0, classic-refit 0, hybrid-refit 0). Le préchauffage précède l'export des timestamps. Les constructions initiales n'y figurent pas.
