# Parcours MDLAS dans les scènes proches

## Résultat

Sur la RX 9070, le surcoût de la sonde de référence reste de **0,637 ms GPU (+42,8 %)** à proximité. Les contrôles de cette campagne le reproduisent. Les partitions spatiales et la permutation Morton augmentent le temps GPU. L'éclairage à moins de VGPR et la variante HSR n'apportent pas de gain attribuable à la passe modifiée. Le prototype à deux TLAS préserve le hit le plus proche dans la sonde, mais augmente le temps GPU et la mémoire des structures. Le rendu conserve donc le code de `46986ee`.

La campagne utilise Windows, Vulkan et l'ICD AMD expérimental 26.20.25.01 LLPC (pilote Windows 32.0.32025.1005). La sonde exécute 120 trames après 20 trames de préchauffage, en 3840 × 2160 native. Cauldron utilise la même résolution, le Classifier huit taps, le raffinement 16/40 rayons et le HSR adaptatif. FSR, Frame Generation et VSync sont désactivés. Le seuil est de 0,10 % des pixels dont au moins un canal RGB diffère de plus de deux niveaux. La référence Cauldron est `classic-refit` avec le pipeline KHR corrigé. Les références classiques longues proviennent du cache de la campagne précédente et ont passé la vérification d'alignement du script de comparaison. Le natif et la variante HSR ont été rejoués dans les deux ordres, sans autre charge GPU lancée par cette étude.

## 1. Organisation spatiale

Le prototype divise les feuilles en MDLAS frères à partir des AABB calculées sur les sommets transformés. Il examine les trois axes, avec un coût qui pondère la surface de chaque groupe par son nombre de feuilles et pénalise le recouvrement. Les plafonds 12, 8 et 4 sont des limites de taille des groupes. Les feuilles, les transformations et les placements sont conservés. Les groupes restent en MDLAS et la hiérarchie conserve un seul niveau MDLAS.

| Plafond | GPU proche ms | Dispatch proche ms | AS proche ms | GPU éloigné ms | GPU 100 poses ms | Résultat AS dense Mio | Instances TLAS denses |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Original | 2,126 | 1,919 | 0,171 | 0,541 | 0,342 | 2,107 | 4 096 |
| 12 | 2,209 | 1,961 | 0,182 | 0,556 | 0,417 | 3,356 | 8 642 |
| 8 | 2,310 | 2,085 | 0,184 | 0,563 | 0,745 | 4,610 | 13 066 |
| 4 | 2,712 | 2,471 | 0,202 | 0,649 | 0,871 | 7,754 | 24 635 |

Les 18 BLAS restent identiques. Dans la scène dense, le nombre de structures MDLAS distinctes passe de 10 à 27, 50 ou 93. Le plafond 4 réduit les FPS de la sonde proche de 465,58 à 361,41 et le 1 % low de 375,30 à 284,61. Le temps CPU de soumission monte de 2,125 à 2,782 ms. Pour 100 poses, le nombre de structures MDLAS distinctes passe de 100 à 604, et le dispatch de 0,237 à 0,538 ms. L'écart maximal face au classique dans ces captures binaires est de 0,00013 %. Les groupes plus petits accroissent à la fois le nombre de références et le coût du dispatch. Les horodatages ne permettent pas de mesurer combien de ces références sont visitées par le matériel, ni les recouvrements entre nœuds internes après construction par le pilote.

## 2. Cohérence des requêtes

La sonde compare l'ordre linéaire à la permutation Morton dans des tuiles 8 × 8. La permutation est bijective. Chaque coordonnée reçoit le même rayon et le résultat est écrit à la même adresse de pixel. Le `Proceed()` unique reste en place pour cette sonde binaire. Les lectures des statistiques de l'expérience précédente sur la transposition 4 × 8 n'ont justifié aucun nouveau passage de cette variante.

| Scène | Classique linéaire GPU ms | MDLAS linéaire GPU ms | MDLAS Morton GPU ms | Dispatch MDLAS linéaire → Morton ms |
|---|---:|---:|---:|---:|
| Dense proche | 1,491 | 2,141 | 2,200 | 1,914 → 1,975 |
| Dense éloignée | 0,941 | 0,542 | 0,555 | 0,378 → 0,392 |
| 100 poses | 0,503 | 0,341 | 0,352 | 0,236 → 0,246 |

Les comparaisons au classique comptent le même nombre de pixels hors seuil dans les deux ordres. La permutation ajoute du coût dans les trois cas MDLAS. La mesure comprend le calcul de la permutation et les écritures image. Elle ne permet pas de déduire la divergence matérielle, ni d'écarter un autre regroupement directionnel.

## 3. Registres et validation Cauldron

| Pipeline / variante | Ombres multisample VGPR | Reconstruction VGPR | Éclairage VGPR | HSR VGPR |
|---|---:|---:|---:|---:|
| KHR corrigé, audit | 53 | 56 | 142 | 166 |
| Natif optimisé | 78 | 79 | 154 | 166 |
| Données du hit extraites avant le calcul des matériaux HSR | 78 | 79 | 154 | 166 |
| Visibilité avant le calcul matériau dans l'éclairage | 78 | 79 | 145 | 166 |

Les valeurs proviennent de `VK_AMD_shader_info`. L'éclairage différé après visibilité réduit ses VGPR de 154 à 145 et augmente ses SGPR de 83 à 87. À 60 trames, sa passe passe de 26,602 à 26,460 ms, tandis que le GPU total passe de 34,562 à 35,307 ms. La variante HSR extrait les indices du hit, les barycentriques et le transform avant les accès matériau et sommet. À 60 trames, HSR passe de 3,722 à 3,700 ms et le GPU total de 34,562 à 34,840 ms. Cette variante a été retenue pour le contrôle long afin de départager ces signaux faibles.

| Ordre / variante | GPU ms | CPU ms | FPS | 1 % low | Éclairage ms | HSR ms | Ombres / reconstruction ms | BLAS / TLAS / MDLAS ms | VRAM méd. Mio | RGB > 2 vs classique |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Aller, classique corrigé | 29,173 | 29,251 | 33,86 | 24,82 | 20,524 | 2,956 | 1,023 / 0,608 | 0,028 / 0,150 / — | 2 513,3 | — |
| Aller, natif | 35,221 | 35,601 | 28,27 | 21,71 | 24,805 | 4,080 | 1,340 / 0,704 | 0,232 / 0,095 / 0,025 | 2 513,1 | 0,00045 % |
| Aller, variante HSR | 34,670 | 34,973 | 28,68 | 22,04 | 24,890 | 4,089 | 1,344 / 0,704 | 0,229 / 0,095 / 0,025 | 2 522,1 | 0,00045 % |
| Retour, classique corrigé | 28,951 | 29,041 | 34,11 | 24,82 | 20,476 | 2,965 | 1,005 / 0,605 | 0,028 / 0,144 / — | 2 491,3 | — |
| Retour, natif | 35,001 | 35,274 | 28,41 | 21,98 | 24,857 | 4,084 | 1,337 / 0,702 | 0,231 / 0,095 / 0,025 | 2 513,3 | 0,00045 % |
| Retour, variante HSR | 34,720 | 35,132 | 28,59 | 21,90 | 24,849 | 4,059 | 1,340 / 0,703 | 0,231 / 0,095 / 0,025 | 2 253,7 | 0,00045 % |

Chaque ordre mesure 600 trames. La capture terminale de simulation est appariée. Le natif et la variante HSR ont des captures RGB identiques à chaque ordre. Ils utilisent tous deux 322 instances MDLAS sur 416 instances TLAS, avec 0,218 Mio de résultat TLAS + MDLAS contre 2,107 Mio pour le classique. Les résultats BLAS sont comptabilisés séparément. La série retour initiale du candidat s'est terminée par une erreur d'accès Windows à la fermeture. Elle a été écartée et rejouée avec succès avant le témoin retour.

La différence GPU totale est de −0,551 et −0,281 ms face au natif, mais la passe effectivement modifiée évolue de **+0,009 et −0,025 ms**, avec 166 VGPR dans les deux cas. Le candidat reste à +5,497 et +5,769 ms face au classique. Sur le quartier dense animé à ×2,5, 120 trames donnent 20,750 → 20,213 ms GPU, 48,41 → 49,13 FPS et 31,42 → 31,66 en 1 % low. La passe modifiée varie de 3,793 à 3,803 ms et les captures correspondent pixel à pixel. Les deux cas exercent 467 instances MDLAS. La baisse du GPU total ne se reproduit pas dans la passe ciblée. Les variations des autres passes et de résidence VRAM restent dans les observations. La variante est conservée à titre expérimental. Elle n'a pas été soumise à une campagne longue dédiée à une caméra éloignée dans Cauldron. Les mesures éloignées de la campagne couvrent les variantes de sonde des sections 1, 2 et 4.

## 4. Pipelines spécialisés

Le prototype construit deux TLAS à partir des mêmes placements et géométries, un TLAS classique pour les placements d'abscisse négative et un TLAS MDLAS pour les autres. Le pipeline KHR ne porte pas le flag AMDX. La séparation emploie une marge conservatrice de 32 unités pour les scènes de la sonde, dont les rotations, translations et sommets bornent l'écart à 26,366 unités sur X. Les deux dispatchs testent le segment complet contre les zones conservatrices. Le premier écrit la distance exacte du hit en 32 bits. Une barrière image précède le second dispatch, qui borne sa requête par le hit courant et conserve le plus proche. La présence d'un hit donne l'occlusion binaire. Les shaders de référence dans le tableau exécutent également une requête de hit le plus proche. Les temps ne sont donc pas directement comparables à ceux de la sonde à résultat binaire des sections précédentes.

| Scène | GPU classique / natif / deux TLAS ms | Dispatch natif → deux TLAS ms | Passes AS natif → deux TLAS ms | Résultat AS natif → deux TLAS Mio | Pixels > 2 face au natif |
|---|---:|---:|---:|---:|---:|
| Dense proche | 1,772 / 3,328 / 3,849 | 3,075 → 3,425 | 0,177 → 0,362 | 2,107 → 12,010 | 1 |
| Dense éloignée | 0,847 / 0,731 / 0,880 | 0,564 → 0,577 | 0,155 → 0,296 | 2,107 → 12,010 | 0 |
| 100 poses | 0,505 / 0,390 / 0,589 | 0,284 → 0,365 | 0,102 → 0,218 | 2,127 → 5,327 | 3 |

Le proche tombe de 298,70 à 255,49 FPS dans la sonde et de 237,00 à 198,12 en 1 % low. La construction, les deux dispatchs complets, la classification et le stockage intermédiaire sont inclus dans le GPU total. Un contrôle proche sans branches de classification donne 3,913 ms GPU et 3,417 ms pour les dispatchs, face à 3,849 et 3,425 ms. Il s'agit d'une comparaison courte dans deux lancements et elle n'isole pas le coût de la branche. À la capture diagnostique, les 8 294 400 rayons visitaient les deux TLAS. L'origine à X = 22 se trouvait dans la marge commune des deux domaines et la classification ne pouvait éliminer aucun TLAS. La sonde valide la distance visible et l'occlusion binaire aux captures. Elle n'exerce ni la récupération des matériaux à travers les deux TLAS, ni les ombres et réflexions complètes de Cauldron. Aucun système de files compactées n'a été déployé. Ce découpage n'a pas justifié son intégration.

## Limites du diagnostic et reprise

Les essais établissent trois observations distinctes. Les petits groupes ont multiplié les références sans réduire le temps du dispatch. La permutation Morton testée a dégradé le temps complet. Les deux TLAS ont augmenté le coût AS et la scène proche a effectivement envoyé tous les rayons de la capture diagnostique dans les deux zones. Aucune de ces observations ne départage de façon générale les cycles de traversée, les tests de boîte et les défauts de cache propres à l'implémentation MDLAS.

Les horodatages mesurent la passe ou le dispatch, avec le code du shader et les accès associés. `VK_AMD_shader_info` décrit les registres et le code compilé. Il ne mesure ni les visites de nœuds, ni les cycles du bloc d'intersection, ni l'occupation dynamique. L'interface AMDX expose le contrat de construction des structures et du pipeline. La topologie du BVH construit, les événements de cache du parcours et les cycles par type de nœud restent hors de portée des mesures de cette campagne. Attribuer le reliquat au pilote ou au matériel demanderait des compteurs correspondants, ou un outil AMD capable de les exposer avec cet ICD. La baisse statique des VGPR et les chronométrages disponibles ne suffisent pas à cette attribution.

Le ZIP de preuves conserve les JSON par trame, les journaux, les captures appariées, les statistiques ISA et les sources de prototypage. Pour rejouer les cas Cauldron, réutiliser `Run-Target-Mlas.ps1` et le cache `Run-HsrStudy.ps1`, avec des répertoires distincts pour les deux ordres. Pour la sonde, les scripts Python indiquent le répertoire de build, l'ICD, les fixtures et les commandes de rendu. Appliquer le patch expérimental concerné dans une copie du Playground et reconstruire l'exécutable qu'attend le script. Les expériences utilisent des noms de sortie distincts. La version suivie de Cauldron conserve le cache, le refit, les ombres, le HSR et la simplification de `Proceed()` validés précédemment.

Spécifications Vulkan utilisées pour le contrat de pipeline et les statistiques de compilation. [VK_AMDX_multi_level_acceleration_structure](https://docs.vulkan.org/features/latest/features/proposals/VK_AMDX_multi_level_acceleration_structure.html) · [vkGetShaderInfoAMD](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetShaderInfoAMD.html)
