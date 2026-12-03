# Optimisation ciblée du RT-MLAS sous Vulkan

## Résultat

Le cache MDLAS est limité par les octets réservés au résultat, aux instances et au scratch. Les clés des poses absentes peuvent être retirées et leurs allocations peuvent être réemployées. Le parcours des triangles du chemin Vulkan passe par un seul appel à `Proceed()` dans les modes qui peuvent tracer des MDLAS. Les budgets de rayons, les plages, les masques, la reconstruction des ombres, le HSR et le refit BLAS restent identiques.

Sur les deux séries de 600 trames du quartier humide, **l'appel unique gagne 1,220 et 1,213 ms** face au natif historique. Avec le nouveau cache, il gagne 1,345 et 1,307 ms face au cache seul. Le combiné reste environ 0,33 ms derrière le natif historique, avec **322 MDLAS actifs au lieu de 273**. Sur l'essai court dense rapide, le combiné devance le natif historique de 0,365 ms, avec 467 MDLAS actifs au lieu de 395. Le classique corrigé garde le meilleur temps GPU sur les campagnes Cauldron proches. Les résultats ne justifient pas de changer le choix de disposition par défaut.

## 1. Saturation du cache

L'ancienne table des signatures et celle des structures étaient limitées à 256 entrées et conservaient les clés jusqu'à l'invalidation du contenu. Deux phénomènes fabriquaient des clés nouvelles. La soustraction de translations mondiales introduisait des différences de représentation pour des placements répétés. Les rotations interpolées d'un enfant animé produisaient de véritables transformations différentes, même après avoir réparé la précision des placements. Les deux phénomènes expliquent que le prototype local de l'audit abaissait le nombre de clés tôt dans le trajet, puis retrouvait le plafond sur les séries longues.

- Le chemin retenu utilise la matrice locale glTF ou celle de l'animation lorsque sa recomposition reproduit exactement la transformation mondiale. Le repli par soustraction vérifie que l'addition redonne l'original. Les clés conservent les transformations, les références BLAS, les IDs, les masques et les flags complets. Il n'y a pas de quantification de pose.
- Le moteur collecte les signatures visibles par le gestionnaire avant de résoudre le premier MDLAS. Les signatures demandées sont protégées du recyclage, quel que soit leur ordre. Les placements identiques partagent un résultat au sein de la trame. Les signatures continuellement demandées restent résidentes. Une pose inactive depuis au moins huit trames peut céder ses buffers à une nouvelle pose qui a le même nombre de feuilles. Le TLAS est reconstruit lorsqu'une adresse recyclée conserve la même valeur mais change de bornes.
- La capacité correspond à 1/512 du budget de mémoire locale observé à l'initialisation, bornée entre 8 et 32 Mio. Sous pression, les signatures inactives les plus anciennes passent en retraite jusqu'à la fin des commandes déjà soumises. Le cache compte les octets en retraite tant que le GPU les utilise. Les barrières de la file graphique ordonnent les lectures des trames antérieures et les écritures de réemploi. Le compteur « évictions » compte la disparition d'une clé, y compris quand son stockage est recyclé. Le compteur « recyclages » isole ces réemplois.
- Le chemin retenu reconstruit le MDLAS dans son stockage existant. Une variante a confronté `UPDATE` au même cache, uniquement avec le même nombre et les mêmes métadonnées de feuilles dans le même ordre. Sur la scène à 72 animations indépendantes, 120 trames donnent 1,560 → 0,448 ms pour la passe MDLAS et 18,555 → 17,547 ms GPU total. À shaders et chronométrage identiques, `UPDATE` réduit ensuite la médiane MDLAS de 1,605 à 0,459 ms à l’aller, puis de 1,608 à 0,457 ms au retour. Le GPU total baisse de **0,845 et 1,066 ms** et aucune des deux captures ne dépasse le seuil RGB. Les médianes de sélection et les données de VRAM sont dans les preuves. Le prototype réserve la capacité `ALLOW_UPDATE` pour tous ses MDLAS. Il reste séparé jusqu’à validation de son coût sur des scènes statiques et mixtes.
- Le cache reste invalidé au déchargement d'un bloc de contenu selon le contrat existant de Cauldron. Les tests longs couvrent les nouvelles poses, dont une scène de 72 canopées animées en déphasage indépendant. Ils n'exercent pas la pression maximale du budget d'un monde en streaming.

| Configuration | Point AS | Signatures demandées | Hits entre trames | Partages intra-trame | Défauts / constructions | Recyclages / évictions | Budgets bloqués | MDLAS actifs | Trois buffers Mio |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Cache seul, quartier humide aller | 630 | 5 | 2505 | 197491 | 610 / 610 | 598 / 598 | 0 | 322 | 0,104 |
| Cache seul, quartier humide retour | 630 | 5 | 2489 | 196223 | 606 / 606 | 594 / 594 | 0 | 322 | 0,104 |
| Dense, 1 200 trames | 1170 | 5 | 4711 | 535458 | 1084 / 1084 | 1072 / 1072 | 0 | 467 | 0,104 |
| Dense, 72 animations déphasées, 1 200 trames | 1170 | 76 | 4651 | 453169 | 83433 / 83433 | 82853 / 82853 | 0 | 467 | 4,375 |

Le quartier dense synchronisé se stabilise à 12 allocations. Avec 72 déphasages, il stabilise 580 allocations et 4,375 Mio pour les trois buffers dans cette campagne. Le faible taux de hits inter-trames des poses déphasées est compatible avec un fort taux de recyclage du stockage. Dans les tests à 600 trames, la sélection CPU du cache augmente d'environ 0,6 ms. Elle inclut la mesure des signatures et la soumission des reconstructions. Le cache résout la saturation et maintient la couverture des MDLAS. Son coût CPU doit rester suivi sur les grands mondes.

## 2. Parcours proche

Le constructeur Vulkan de Cauldron émet des triangles. Les requêtes d'ombres et de réflexions gardent `CullNonOpaque`. Dans ces conditions, les triangles opaques sont traités par le premier appel à `Proceed()`, et les triangles non opaques sont éliminés. Il ne reste aucun candidat à traiter dans une boucle shader. Ce chemin garde l'arrêt au premier hit des ombres et le hit le plus proche des réflexions. La spécialisation est activée dans les variantes Vulkan qui peuvent réellement parcourir des MDLAS. [Vulkan, opacité des ray queries](https://docs.vulkan.org/spec/latest/chapters/raytraversal.html#ray-opacity-culling)

La transposition des lanes dans les tuiles 8 × 8 a fait l'objet d'un essai séparé. Ce test préserve les positions, le bruit associé au pixel et les mêmes volumes de rayons. Le différentiel est joint comme expérience, sans promotion sur le contrôle court seul. Lors de l'audit précédent, le découpage vertical simple augmentait le recouvrement des boîtes et dégradait les performances. Il n'a pas été relancé.

Une architecture à deux pipelines demande deux TLAS distincts. Un pipeline KHR ne peut jamais lier un TLAS contenant un MDLAS. La classification doit porter sur le **segment du rayon** et les bornes des deux ensembles. La position du pixel ne suffit pas pour garantir un hit hors zone. Quand le rayon peut toucher les deux ensembles, les ombres peuvent s'arrêter au premier hit. Les réflexions doivent choisir le plus petit t valide, en limitant le second segment si un hit a déjà été trouvé. Ce schéma implique des files, une classification et potentiellement deux parcours. Il reste au stade de conception, sans mesure ni gain revendiqué. [Flag de création AMDX](https://docs.vulkan.org/features/latest/features/proposals/VK_AMDX_multi_level_acceleration_structure.html)

En gardant le même flag AMDX, le pilote rapporte **82 → 78 VGPR** pour les rayons multisample, **83 → 79** pour la reconstruction et **158 → 154** pour l'éclairage. Le HSR reste à 166 VGPR. Les variantes ont été interrogées via VK_AMD_shader_info. Le test de cohérence 4 × 8 a été limité au contrôle court.

La sonde indépendante écrit un résultat binaire par rayon, avec la même géométrie et les mêmes rayons dans les deux shaders. Elle n'inclut ni les matériaux ni le HSR. Dans ces essais, le bénéfice MDLAS en vue éloignée et avec 100 poses est préservé.

| Sonde 4K | Classique seul, boucle → appel ms | MDLAS, boucle → appel ms | Dispatch MDLAS ms | Écart RGB max. |
|---|---:|---:|---:|---:|
| Dense proche | 1,510 → 1,487 | 2,195 → 2,124 | 1,968 → 1,902 | 0,00005 % |
| Dense éloignée | 0,992 → 0,962 | 0,569 → 0,543 | 0,403 → 0,379 | 0,00000 % |
| 100 poses dynamiques | 0,478 → 0,491 | 0,355 → 0,342 | 0,249 → 0,237 | 0,00013 % |

## 3. Validation

RX 9070, Windows, pilote AMD officiel 26.20.25.01 LLPC (32.0.32025.1005), ICD explicite. Cauldron en 3840 × 2160 native sans FSR, Frame Generation ni VSync, avec Classifier huit taps, 16 rayons initiaux, 40 rayons secondaires et HSR adaptatif. Les deux séries de 600 trames inversent l'ordre des variantes. Les captures sont prises à la même trame de simulation et comparées au seuil de 0,10 % de pixels dont un canal diffère de plus de deux niveaux RGB. Le classique est `classic-refit` avec le pipeline KHR corrigé par l'audit. Les témoins natifs avec et sans cache conservent le même réglage natif de construction de BLAS. Les gains sont donc attribués entre variantes natives, et le classique corrigé reste le barème de performance.

Les médianes de passe incluent les instructions du shader et les barrières mesurées. Le comptage d'ISA et les statistiques de registres sont statiques. Les cycles matériels du parcours et l'occupation effective restent hors de portée des mesures disponibles. La mémoire AS Cauldron dans les tableaux est la capacité de résultat TLAS + les résultats MDLAS résidents. Le cache comptabilise séparément ses trois buffers. La VRAM provient du budget Vulkan. Les FPS et le 1 % low se fondent sur les intervalles réels des trames.

### Quartier humide, 600 trames, aller

| Variante | GPU ms | CPU ms | FPS | 1 % low | Sélection CPU ms | Éclairage RT ms | HSR ms | BLAS ms | TLAS ms | MDLAS ms¹ | MDLAS actifs | AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Classique corrigé | 29,173 | 29,251 | 33,86 | 24,82 | 0,121 | 20,524 | 2,956 | 0,028 | 0,150 | — | 0 | 2,107 | 2513,3 / 2514,3 | 0,00000 % |
| Natif historique | 34,466 | 34,643 | 28,95 | 21,96 | 0,219 | 24,453 | 3,974 | 0,236 | 0,103 | — | 273 | 1,926 | 2251,2 / 2286,1 | 0,00045 % |
| Cache seul | 36,151 | 36,531 | 27,52 | 21,87 | 0,826 | 25,852 | 4,081 | 0,235 | 0,096 | 0,025 | 322 | 0,218 | 2497,7 / 2499,9 | 0,00045 % |
| Proceed seul | 33,247 | 33,439 | 30,04 | 23,90 | 0,231 | 23,264 | 3,905 | 0,237 | 0,109 | — | 273 | 1,926 | 2513,9 / 2514,4 | 0,00045 % |
| Combiné | 34,805 | 35,123 | 28,64 | 24,73 | 0,833 | 24,643 | 4,061 | 0,236 | 0,096 | 0,025 | 322 | 0,218 | 2514,6 / 2514,7 | 0,00045 % |

### Quartier humide, 600 trames, retour

| Variante | GPU ms | CPU ms | FPS | 1 % low | Sélection CPU ms | Éclairage RT ms | HSR ms | BLAS ms | TLAS ms | MDLAS ms¹ | MDLAS actifs | AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Classique corrigé | 28,951 | 29,041 | 34,11 | 24,82 | 0,112 | 20,476 | 2,965 | 0,028 | 0,144 | — | 0 | 2,107 | 2491,3 / 2492,3 | 0,00000 % |
| Natif historique | 34,491 | 34,563 | 28,95 | 22,02 | 0,222 | 24,364 | 3,956 | 0,237 | 0,104 | — | 273 | 1,926 | 2513,6 / 2514,4 | 0,00045 % |
| Cache seul | 36,123 | 36,364 | 27,59 | 21,36 | 0,826 | 25,872 | 4,066 | 0,235 | 0,096 | 0,025 | 322 | 0,218 | 2513,4 / 2514,6 | 0,00045 % |
| Proceed seul | 33,278 | 33,433 | 30,03 | 23,04 | 0,216 | 23,289 | 3,904 | 0,235 | 0,103 | — | 273 | 1,926 | 2512,4 / 2513,9 | 0,00045 % |
| Combiné | 34,816 | 35,054 | 28,60 | 22,83 | 0,816 | 24,722 | 4,074 | 0,236 | 0,097 | 0,025 | 322 | 0,218 | 2504,3 / 2507,3 | 0,00045 % |

### Quartier dense, 120 trames, animation et caméra ×2,5

| Variante | GPU ms | CPU ms | FPS | 1 % low | Sélection CPU ms | Éclairage RT ms | HSR ms | BLAS ms | TLAS ms | MDLAS ms¹ | MDLAS actifs | AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Classique corrigé | 16,067 | 16,255 | 60,97 | 44,53 | 0,153 | 8,229 | 2,544 | 0,027 | 0,165 | — | 0 | 4,210 | 2164,4 / 2213,7 | 0,00000 % |
| Natif historique | 20,791 | 21,356 | 47,82 | 31,85 | 0,315 | 10,797 | 3,925 | 0,242 | 0,117 | — | 395 | 1,969 | 2173,9 / 2227,1 | 0,00077 % |
| Cache seul | 21,216 | 21,365 | 47,81 | 32,64 | 1,213 | 11,114 | 3,812 | 0,238 | 0,109 | 0,024 | 467 | 0,350 | 2184,4 / 2222,6 | 0,00077 % |
| Combiné | 20,426 | 20,496 | 49,58 | 33,45 | 1,176 | 10,606 | 3,771 | 0,241 | 0,110 | 0,024 | 467 | 0,350 | 2167,9 / 2227,4 | 0,00077 % |

¹ Médiane des trames où une construction MDLAS est horodatée. Les compteurs d'endurance indiquent séparément les constructions cumulées.

Le binaire issu du code retenu a été recompilé et testé en 4K sur 60 trames. Le contrôle a exercé 322 instances MDLAS et un écart > 2 de 0,00017 %.

## Preuves et reprise

Les preuves incluent les journaux de cache, les chronométrages par trame, les captures appariées, les sondes Vulkan et les scripts de reproduction. Réutiliser les sorties de chaque cas avec `Run-HsrStudy.ps1`. Une nouvelle série en ordre inverse utilise une sortie indépendante. Le script de comparaison vérifie le pilote, les paramètres graphiques, les scènes, la trame de simulation terminale et le seuil RGB.
