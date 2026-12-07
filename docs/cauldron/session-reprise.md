# Reprise Cauldron 2 Vulkan

## Reprise RT-MLAS

- Parcours MDLAS proche, campagne 4K. Les partitions spatiales, Morton 8 × 8 et les deux TLAS sont écartés. Le réordonnancement de la visibilité réduit les VGPR de la passe éclairage sans gain GPU validé. La variante HSR donne des captures identiques au natif, mais aucun gain stable sur la passe modifiée en 600 trames dans les deux ordres. Le code de rendu reste celui de `46986ee`. Voir le [rapport du parcours proche](rt-mlas-near.md).

- Cache MDLAS ciblé. Les signatures locales exactes sont dédupliquées par trame. Le cache recycle les allocations de poses inactives et utilise un budget en octets. L'endurance 1 200 trames avec 72 canopées déphasées confirme le recyclage après le seuil de saturation historique et maintient les MDLAS actifs.
- Parcours proche. Un seul appel à Proceed pour les ray queries Vulkan sur triangles avec rejet du non-opaque réduit le GPU du natif historique d'environ 1,2 ms sur les deux ordres longs. Le cache et la spécialisation sont conservés. Le classique corrigé reste plus rapide sur les quartiers proches. Voir le [rapport d’optimisation ciblée](rt-mlas-targeted.md).

- Audit du parcours Vulkan. Le flag pipeline AMDX est réservé aux modes pouvant utiliser un MDLAS. Sur le quartier humide à 4K native, la correction gagne 2,143 et 1,954 ms GPU sur 600 trames dans les deux ordres, sans dépassement du seuil RGB. Les désassemblages montrent l'effet du flag sur les VGPR et le code des requêtes. Le natif reste plus lent que la référence classique corrigée sur le quartier dense. Voir le [rapport de diagnostic RT-MLAS](rt-mlas-audit.md).

- RX 9070 passée au pilote AMD 26.20.25.01 LLPC (Windows 32.0.32025.1005). Pour cette campagne, VK_DRIVER_FILES sélectionne le manifeste de l'ICD expérimental et les couches implicites sont désactivées. Exiger une instance MDLAS effective dans les exports en plus de la version de pilote.
- Le mode classic-refit est une option Vulkan validée sur le quartier humide HSR à 4K native. Deux ordres de 600 trames donnent 0,534 et 0,157 ms de gain GPU face à classic, avec zéro pixel au-delà de deux niveaux RGB sur les deux captures. Le profil de production reste classic.
- Le prototype hybride économise 41,0 % de mémoire de résultat TLAS + MDLAS mais ne réduit pas le GPU de façon reproductible face à classic-refit. Son code expérimental et les exports restent disponibles dans l'archive de preuves de la campagne. Consulter le [rapport RT-MLAS](rt-mlas-results.md) avant de refaire ces essais.

## Historique ombres et HSR

- Base de rendu `d9429e0`. Base du Classifier `a30f337`. La phase workflow ajoute exclusivement des outils et de la documentation. Aucun changement de pilote.
- RX 9070, Adrenalin expérimental 26.20.25.01 LLPC, Vulkan 3840 × 2160 native. FG, upscaling, VSync et réflexions désactivés pour les études d’ombres.
- **Classifier seul**. Huit taps, garde de tuiles 2 et 40 rayons. Gain GPU de 2,55 à 3,59 ms sur deux séries de 600 trames. Écart RGB au plus 0,07804 % sur les captures denses vérifiées. Les quatre taps échouent à la capture de durée 240. À faible budget, l’intérêt dépend du coût réel.
- **Raffinement seul**. R32, 16 rayons initiaux, voisinage de deux pixels. Gain GPU de 2,09 à 3,66 ms sur deux séries de 600 trames. Écart de 0,04222 % sur leurs captures. Les surfaces incertaines complètent le budget à 40 rayons.
- **Combiné**. Classifier huit taps, 16 rayons initiaux, voisinage trois et recontrôle des contradictions du masque. Gain GPU de 4,30 à 4,69 ms face au direct sur deux séries de 600 trames. Écart de 0,06278 % sur la capture longue. Les autres directionnelles restent à 40 rayons. Gain également observé en MDLAS et hybride.
- **Écartés**. Denoiser AMD à un rayon, filtres spatial et temporel mono-rayon, raffinement huit rayons sur la capture de durée 240. L’intermédiaire R16 est visuellement identique sur un contrôle et reste expérimental faute de gain isolé. Une branche de budget dynamique a causé deux sorties en erreur à la fermeture. Elle a été retirée et les mesures correspondantes sont exclues.
- **HSR Vulkan**. Base workflow `428eef9`, intégration `f9aa457`, corrections et variantes `5458b7f` sur `hsr-vulkan-validation`. Table des matériaux hors champ, listes indirectes et port du Reflection Denoiser AMD avec historiques compatibles et dispatch 2D. Le Classifier huit taps et le raffinement à seize rayons initiaux ont été exécutés ensemble avec le chemin HSR.
- **Choix HSR**. La fusion diminue le coût du HSR à deux files sur les essais courts. La variante filtrée améliore le PSNR face à RT32 mais échoue au seuil RGB. Le RT32 n'est pas convergé au seuil strict. Aucun profil hybride n'est encore recommandé face au direct.
- **HSR adaptatif par tuiles**. Sur 600 trames en aller et retour, gain GPU de 1,04 à 1,69 ms à vitesse normale et de 0,89 à 0,95 ms à ×2,5, sous le seuil RGB de 0,10 % sur les captures vérifiées. [Protocole et résultats](reflections-vulkan.md#mesures-appari%C3%A9es-du-parcours-adaptatif).
- **Pilote observé**. Adrenalin 26.11.2 LLPC lors de la validation des corrections. Cauldron signale l'absence de `VK_AMDX_multi_level_acceleration_structure`. Les tests `native` et `adaptive` ont exercé le repli BLAS/TLAS. Garder les chiffres historiques +14,6 %, +20,3 % et 16,57 → 20,96 ms GPU séparés de cette étude.
- **Reprise et preuves**. Lire le [rapport HSR](hsr-results.md), puis le [guide des réflexions](reflections-vulkan.md) et le [runbook](../../.agents/skills/cauldron-vulkan-benchmarks/references/runbook.md). Les captures, données et bundles HSR se trouvent dans `outputs/cauldron-hsr-vulkan`, au-dessus du répertoire `work`. Les preuves historiques d'ombres restent dans `outputs/cauldron-shadow-classifier` et `outputs/cauldron-shadow-denoiser`.

## Phase-one closeout

Le profil de performance est `classic-refit` avec le pipeline KHR corrigé. L'option `hybrid-refit` réintègre la sélection éloignée et son hystérésis dans le cache MDLAS actuel. Le [contrôle de 60 trames](phase-one-validation.md) confirme des MDLAS actifs, une capture RVB identique et un temps GPU supérieur au classique. Les causes du surcoût en vue proche restent à isoler. Le [rapport technique en anglais](amd-rt-mlas-phase-one.md) résume les mesures et les limites du profilage. La [feuille de route](../ROADMAP.md) décrit les travaux prévus.
