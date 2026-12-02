# Diagnostic du surcoût RT-MLAS sous Vulkan

## Bilan

La création du pipeline compute déclarait RT-MLAS dès que le GPU l'exposait, y compris dans `classic-refit` qui ne fournit aucun MDLAS. La correction limite ce flag aux dispositions `native`, `adaptive` et `switch`. Le pilote, les shaders d'entrée, le refit du BLAS, le TLAS et le rendu sont identiques dans les A/B isolant le flag. Le temps GPU baisse de **2,143 ms** et **1,954 ms** sur les deux ordres de 600 trames. Les captures n'ont **aucun pixel** dont un canal diffère de plus de deux niveaux RGB. L'éclairage RT baisse de 22,365 à 20,525 ms à l'aller et de 22,325 à 20,501 ms au retour.

Sur le quartier dense, le natif continue à perdre du temps GPU face à la référence classique corrigée. Le moteur conserve ses modes native et adaptive existants. La correction validée cible le coût du pipeline classique. Le coût résiduel quand un MDLAS est effectivement parcouru demeure ouvert.

## Causes et hypothèses

| Piste | Intervention et conclusion |
|---|---|
| Intégration du pipeline | **Confirmée.** Le flag AMDX à la création du pipeline compute impose un coût sur la scène 4K même lorsque la structure lue reste un TLAS classique. Les deux séries inversées isolent le flag. Le benchmark initial donnait ce même flag aux deux modes. Il ne suffit donc pas à expliquer tout leur écart initial. |
| Clé des groupes | **Défaut de mutualisation confirmé.** La soustraction des grandes translations mondiales fragmente les clés binaires des placements répétés. Réinjecter la transformation glTF locale si sa recomposition reproduit exactement la transformation mondiale ramène le cache de 256 à 85 entrées et les MDLAS utilisés de 273 à 322 à la trame 90 du quartier humide. Sur le quartier dense court, le résultat TLAS+MDLAS passe de 2,062 à 0,776 Mo. La croissance des signatures des poses animées sature encore le cache à 256 sur les longues séries. Le temps GPU se dégrade alors face au natif témoin dans les deux ordres. Cette variante reste dans le différentiel expérimental. |
| Flags de construction | **Pas de gain significatif** en préférant une construction rapide au parcours rapide pour les MDLAS du prototype local en comparaison courte. Les témoins natif et hybride ont été exécutés avec le même refit dynamique et le même flag de qualité du TLAS que la référence, pour isoler les dispositions. Cauldron et l'exemple AMD utilisent la préférence de parcours rapide pour les BLAS et MDLAS dans leurs chemins de référence. |
| Hiérarchie et volumes | Le groupement dépend du parent glTF et construit un seul niveau MDLAS additionnel. Une partition par étage conserve les feuilles, réduit d'environ 3,1 % la somme des volumes englobants du quartier humide et fait passer les paires de boîtes d'agrégats qui se recouvrent de 98 à 714. Sur GPU, le dispatch d'éclairage passe de 27,85 à 30,79 ms entre le local et la partition. La baisse du volume total prédit mal cette variante. Ces bornes CPU proviennent des accesseurs du glTF en pose de repos. Elles n'exposent pas les nœuds ni les tests du BVH du pilote. |
| Duplications et transformations | L'audit en pose de repos ne détecte aucune paire de boîtes identiques du même mesh parmi les groupes des deux quartiers. Le regroupement historique filtre les parents non purement translatés et vérifie l'aller-retour des translations. Les échelles et rotations des feuilles restent portées par leurs matrices. Le skinning demeure en BLAS direct et le budget de feuilles logiques reste constant au sein du quartier. |
| Masques, opacité et HSR | Cauldron émet des triangles opaques et le masque 0xff. Les masques, flags et IDs de hit viennent de la feuille finale dans la hiérarchie. Les ombres utilisent l'arrêt au premier hit et HSR le hit le plus proche. Remplacer le rejet du non-opaque par `FORCE_OPAQUE` dans les shaders du runtime de test ne supprime pas l'écart urbain. Les captures HSR et ombres restent sous le seuil sur chaque variante mesurée. |
| Synchronisation | Les buffers d'entrée portent l'usage de construction requis. Le chemin MDLAS synchronise le transfert d'instances vers la construction, les écritures AS vers la lecture du niveau suivant, puis le TLAS vers les shaders. Les timestamps distinguent BLAS/refit, MDLAS et TLAS. Des écarts persistent dans le dispatch avec le TLAS plus rapide à construire, et sur la sonde sans éclairage Cauldron. Aucune mesure n'isole un coût matériel de synchronisation ou n'établit une saturation mémoire. |
| Cohérence des rayons et pilote | La vue proche et la vue éloignée de la **même scène dense** inversent le signe du coût du dispatch minimal. Le banc à nombreuses poses dynamiques bénéficie également du MDLAS. Le volume de hits, le chemin BVH, les caches et le traitement des transformations peuvent varier avec le cadrage. Les essais ne distinguent pas ces facteurs entre eux. La conclusion ne se généralise ni à toutes les scènes ni à d'autres pilotes. |

Sources primaires pour les flags, la hiérarchie et les exemples. [Vulkan AMDX](https://docs.vulkan.org/features/latest/features/proposals/VK_AMDX_multi_level_acceleration_structure.html) · [Spécification des AS Vulkan](https://docs.vulkan.org/spec/latest/chapters/accelstructures.html) · [GPUOpen RT-MLAS](https://gpuopen.com/learn/amd-rt-mlas-vulkan/) · [Acceleration Structure Playground](https://github.com/GPUOpen-LibrariesAndSDKs/AccelerationStructurePlayground)

## Mesures

Cauldron utilise la RX 9070 et le package AMD officiel 26.20.25.01 LLPC, avec son ICD expérimental explicite. Tous les A/B Cauldron utilisent le rendu et l'affichage à 3840 × 2160, sans upscaling, Frame Generation ni VSync, avec le Classifier huit taps, le raffinement à 16 rayons initiaux et le HSR adaptatif animés à pas fixe. Les colonnes de temps sont des médianes de GPU ou de passe. L'édition KHR de `classic-refit` est nommée `classic-khr` dans les essais. L'ancienne disposition hybride équilibrée pour le refit est `adaptive-refit`. La mémoire AS Cauldron est la capacité de résultat TLAS + les résultats MDLAS mis en cache et exclut le scratch, les entrées et les BLAS. Les logs donnent les instances MDLAS réellement dans le TLAS au dernier point rapporté.

### Quartier humide · 60 trames

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-refit | 33,654 | 28,81 | 23,29 | 0,033 | 0,137 | — | 26,485 | 2,973 | 0 | 2,107 | 2461,8 / 2474,1 | 0,00000 % |
| native-refit | 36,005 | 27,07 | 21,20 | 0,029 | 0,101 | — | 27,768 | 3,680 | 273 | 1,926 | 2402,0 / 2456,4 | 0,00017 % |
| adaptive-refit | 37,391 | 25,73 | 20,43 | 0,039 | 0,130 | — | 29,703 | 3,189 | 228 | 1,008 | 2372,2 / 2460,7 | 0,00002 % |
| classic-khr | 31,411 | 30,53 | 23,66 | 0,028 | 0,137 | — | 24,562 | 2,809 | 0 | 2,107 | 2400,1 / 2446,4 | 0,00000 % |
| native-local | 35,913 | 26,49 | 20,62 | 0,028 | 0,094 | 0,024 | 27,854 | 3,767 | 322 | 0,670 | 2404,3 / 2463,1 | 0,00017 % |
| native-local-build | 35,930 | 26,45 | 20,81 | 0,037 | 0,095 | 0,024 | 27,906 | 3,781 | 322 | 0,689 | 2389,7 / 2463,2 | 0,00017 % |
| native-split | 39,531 | 24,02 | 18,63 | 0,027 | 0,105 | 0,024 | 30,788 | 4,093 | 742 | 0,824 | 2375,3 / 2457,2 | 0,00017 % |

### Quartier dense · 60 trames · ordre inverse

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-refit | 14,503 | 67,28 | 50,29 | 0,027 | 0,165 | — | 6,753 | 2,615 | 0 | 4,210 | 1990,9 / 1990,9 | 0,00000 % |
| native-refit | 17,818 | 55,95 | 41,53 | 0,040 | 0,116 | — | 8,390 | 3,874 | 395 | 1,967 | 2330,7 / 2440,1 | 0,00068 % |
| adaptive-refit | 16,005 | 61,80 | 47,99 | 0,024 | 0,126 | — | 7,669 | 3,017 | 357 | 1,329 | 2323,6 / 2340,2 | 0,00019 % |
| native-local | 16,834 | 58,52 | 50,89 | 0,028 | 0,112 | 0,023 | 7,707 | 3,647 | 467 | 0,740 | 2071,6 / 2173,8 | 0,00068 % |

### Quartier humide · contrôle FORCE_OPAQUE · 60 trames

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-refit | 33,779 | 28,16 | 21,78 | 0,028 | 0,137 | — | 26,237 | 2,934 | 0 | 2,107 | 2192,6 / 2200,1 | 0,00000 % |
| native-local | 36,054 | 26,92 | 24,38 | 0,027 | 0,095 | 0,024 | 27,862 | 3,755 | 322 | 0,268 | 2425,7 / 2466,4 | 0,00017 % |

### Flag du pipeline · quartier humide · 600 trames · aller

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-refit | 31,127 | 31,66 | 22,98 | 0,028 | 0,146 | — | 22,365 | 3,100 | 0 | 2,107 | 2491,1 / 2492,4 | 0,00000 % |
| classic-khr | 28,985 | 34,03 | 24,79 | 0,028 | 0,149 | — | 20,525 | 2,956 | 0 | 2,107 | 2513,3 / 2514,4 | 0,00000 % |

### Flag du pipeline · quartier humide · 600 trames · retour

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-refit | 30,922 | 31,90 | 22,97 | 0,028 | 0,147 | — | 22,325 | 3,089 | 0 | 2,107 | 2263,9 / 2304,2 | 0,00000 % |
| classic-khr | 28,968 | 34,05 | 24,27 | 0,028 | 0,149 | — | 20,501 | 2,970 | 0 | 2,107 | 2477,8 / 2477,8 | 0,00000 % |

### Natif et transformations locales · quartier dense · 600 trames · aller

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-khr | 16,709 | 58,88 | 45,20 | 0,028 | 0,159 | — | 8,444 | 2,524 | 0 | 4,210 | 2229,2 / 2229,8 | 0,00000 % |
| native-refit | 21,621 | 46,21 | 36,95 | 0,028 | 0,112 | — | 11,466 | 3,782 | 395 | 1,967 | 2228,8 / 2229,9 | 0,00064 % |
| native-local | 21,811 | 46,77 | 36,82 | 0,028 | 0,109 | 0,023 | 11,819 | 3,836 | 395 | 1,860 | 2484,4 / 2486,1 | 0,00065 % |

### Natif et transformations locales · quartier dense · 600 trames · retour

| Disposition | GPU ms | FPS | 1 % low | BLAS/refit ms | TLAS ms | MDLAS ms¹ | Écl. RT ms | HSR ms | MDLAS actifs | Résultat AS Mio | VRAM méd./pic Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| classic-khr | 16,366 | 60,97 | 46,42 | 0,026 | 0,158 | — | 8,470 | 2,532 | 0 | 4,210 | 2417,8 / 2419,2 | 0,00000 % |
| native-refit | 21,576 | 46,18 | 36,68 | 0,028 | 0,112 | — | 11,412 | 3,774 | 395 | 1,967 | 2229,1 / 2229,8 | 0,00064 % |
| native-local | 22,015 | 46,49 | 36,41 | 0,026 | 0,110 | 0,023 | 11,769 | 3,815 | 395 | 1,860 | 2297,4 / 2307,2 | 0,00065 % |

¹ Médiane des trames où une construction MDLAS est horodatée. Les constructions initiales précèdent le préchauffage de Cauldron. Les JSON contiennent aussi le nombre de trames concernées.

## Sonde Vulkan à résultats binaires

La sonde réutilise le backend Vulkan et les scènes de l'Acceleration Structure Playground. Chaque pixel produit un rayon primaire et écrit seulement présence ou absence de hit. La variante « premier » termine au premier hit opaque et ignore le closest-hit shader. La variante « proche » exécute un closest-hit shader minimal, sans matériaux, ombres ou rebonds. Le chronomètre couvre l'émission des rayons, le parcours et l'écriture du résultat. Il ne compte pas les cycles de l'unité matérielle de parcours. Les FPS headless du Playground ne sont pas des FPS présentés. Les séries chauffées écartent 20 trames puis en mesurent 120. Le contrôle froid commence immédiatement et mesure 12 trames. Les temps de construction initiale du banc sont exportés séparément des constructions par trame.

| Sonde et scène | GPU classique → MDLAS ms | Dispatch ms | Construction récurrente ms | Résultat AS Mio | MDLAS créés | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|
| closest-far_dense | 0,989 → 0,662 | 0,554 → 0,496 | 0,428 → 0,154 | 19,890 → 2,107 | 10 | 0,00000 % |
| closest-many_poses | 0,470 → 0,373 | 0,279 → 0,266 | 0,184 → 0,102 | 5,697 → 2,127 | 100 | 0,00013 % |
| closest-near | 0,970 → 1,685 | 0,814 → 1,547 | 0,144 → 0,113 | 5,697 → 1,319 | 10 | 0,00001 % |
| closest-near_cold | 1,758 → 2,576 | 1,499 → 2,385 | 0,251 → 0,176 | 5,697 → 1,319 | 10 | 0,00001 % |
| closest-near_dense | 1,808 → 3,488 | 1,537 → 3,251 | 0,227 → 0,169 | 19,890 → 2,107 | 10 | 0,00005 % |
| first-far_dense | 0,923 → 0,523 | 0,486 → 0,359 | 0,431 → 0,154 | 19,890 → 2,107 | 10 | 0,00000 % |
| first-many_poses | 0,479 → 0,338 | 0,278 → 0,233 | 0,189 → 0,102 | 5,697 → 2,127 | 100 | 0,00013 % |
| first-near | 0,861 → 1,318 | 0,704 → 1,193 | 0,142 → 0,109 | 5,697 → 1,319 | 10 | 0,00001 % |
| first-near_dense | 1,460 → 2,130 | 1,214 → 1,921 | 0,234 → 0,172 | 19,890 → 2,107 | 10 | 0,00005 % |

Pour la sonde proche sans chauffe, la construction initiale BLAS / MDLAS / TLAS vaut les valeurs suivantes, avant les mesures par trame.

- component · 4,478 / 0,000 / 0,243 ms
- mdlas · 4,606 / 0,056 / 0,122 ms

## Outils matériels et limite de l'attribution

Radeon Developer Tool Suite officielle du 2 octobre 2026. La CLI RRA détecte le processus et initialise l'API de capture sur le pilote testé, puis renvoie `Failed to enable Raytracing (RRA) feature`. La tentative RGP avec collecte de compteurs ne produit pas de profil exploitable. Les journaux sont conservés. Les timings Cauldron ou Playground ne donnent pas les descentes MDLAS, les tests de boîtes ni les taux de cache matériels. Pour poursuivre l'attribution pilote/matériel, il faudrait une révision du pilote qui expose ces compteurs pour les dispatchs Vulkan en ray query avec MDLAS, et idéalement une comparaison des deux chemins compilés et des compteurs sous le même flux de rayons. [RDP](https://gpuopen.com/rdp/) · [RRA et historique des rayons](https://gpuopen.com/learn/rra_1_3/) · [RGP](https://gpuopen.com/rgp/)

L'API Vulkan `VK_AMD_shader_info` a toutefois fourni les statistiques et l'ISA RDNA 4 des mêmes pipelines compute, avec et sans le flag AMDX. Les données suivantes sont statiques et ne représentent pas les instructions exécutées par rayon.

| Shader | VGPR avec → sans AMDX | Instructions ISA statiques avec → sans AMDX |
|---|---:|---:|
| Ombres multisample | 82 → 53 | 592 → 503 |
| Reconstruction des ombres | 83 → 56 | 884 → 817 |
| Éclairage RT | 158 → 142 | 2 350 → 2 285 |
| HSR adaptatif | 166 → 166 | 4 893 → 4 675 |

Les quatre paires émettent `image_bvh8_intersect_ray` dans les deux configurations et déclarent zéro octet de scratch shader. Le flag suffit donc à modifier la compilation des requêtes. Le banc ne mesure ni les VGPR vivants par instruction ni l'occupation effective, et le nombre d'instructions statiques n'est pas un décompte par rayon. Une optimisation côté pilote pourrait spécialiser le chemin simple à l'intérieur d'un pipeline qui accepte aussi les MDLAS, ou réduire l'état additionnel pour les hiérarchies à un seul niveau MDLAS. La contribution par facteur à l'écart de temps sur le natif demanderait des compteurs ou une comparaison entre versions de ce chemin pilote. [VK_AMD_shader_info](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetShaderInfoAMD.html)

## Reproduction et preuves

Le runner Cauldron utilise les cas et les empreintes existants. Les séries finales ont des dossiers indépendants, avec `-Reverse` au retour et le manifeste/dll explicités via `-CacheInput`. Les preuves conservent les JSON par trame, les logs de structure, le script de sonde, les captures finales de l'A/B du flag et le diff expérimental applicable à `5690d24`. Le build final a été recompilé et testé avec `classic-refit`, `native` et `adaptive`. Les deux derniers modes construisent toujours des MDLAS. La correction est confinée à la création des pipelines compute Vulkan.
