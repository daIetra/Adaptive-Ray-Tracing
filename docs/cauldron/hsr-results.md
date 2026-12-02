# Hybrid Stochastic Reflections sous Vulkan

## Résultat

Cauldron 2 calcule les réflexions d'intersections hors écran à partir de la géométrie, des matériaux et de l'éclairage du quartier. La chaîne dispose de dispatchs indirects, d'un contrôle RT direct à budget réglable et du FidelityFX Reflection Denoiser spatial et temporel. Les optimisations d'ombres à huit taps et seize rayons initiaux sont conservées. Les modes HSR restent expérimentaux.

Sur l'essai aligné de 60 trames, la fusion des deux files fait passer le temps GPU global de **39,88 à 38,20 ms** face au port HSR à deux files. Aucun pixel ne dépasse deux niveaux RGB entre les deux sorties sur la capture correspondante. Le RT direct à un rayon reste devant à **36,92 ms**. Le filtrage améliore le PSNR face au RT direct à 32 rayons, avec une différence RGB très supérieure au seuil strict.

## Intégration et corrections

- **Matériaux hors écran.** La première intégration recherchait une intersection matérielle puis l'éclairait en reprojetant sa position dans le G-buffer. La nouvelle table de surfaces utilise l'indice de l'instance, de la géométrie et du triangle. Elle retrouve les sommets et les UV, interpole la normale et évalue couleur, métal, rugosité, émission et éclairage. L'environnement est utilisé en cas de rayon manqué.
- **Identifiants et durée de vie Vulkan.** Les indices de maillage étaient locaux à chaque glTF. Le chargement successif de plusieurs fichiers pouvait également laisser certains jeux de descripteurs avec l'ancienne table. Les maillages reçoivent un identifiant partagé pour les réflexions, et la table est rebondée sur tous les jeux après la fin des usages en vol. La séparation des définitions de compilation garantit aussi que les shaders d'ombres existants n'incluent pas les types HSR 16 bits.
- **Enchaînement.** La classification compacte les pixels éligibles par vagues. La variante séparée produit une seconde file pour les intersections refusées à l'écran. La variante fusionnée exécute la solution de repli dans le même dispatch et supprime cette liste et une préparation indirecte. La variante sélective envoie certaines directions spéculaires directement au matériel. Le mode à parcours court teste un plafond de 12 itérations.
- **Filtre.** La première liaison plafonnait le dispatch 1D à 65 535 tuiles. À la trame instrumentée, **107 594** tuiles étaient éligibles, laissant jusqu'à **42 059** tuiles hors filtrage. Les trois shaders AMD gardent leurs calculs de reconstruction et indexent désormais une liste compacte en 2D. Le port apporte au SDK une profondeur couleur R32 float et une rugosité R8 UNORM, et choisit le format d'historique normal à partir de l'image Vulkan. Cela corrige les formats de copie et retire les bandes rouges visibles avant correction. [Règles de copie Vulkan](https://docs.vulkan.org/spec/latest/chapters/copies.html)
- **Reproductibilité.** Le projet de l'exécutable liait une bibliothèque Release à emplacement fixe. Le script construit cette bibliothèque avant de produire un exécutable isolé et vérifie au lancement la présence de la table HSR. La caméra suit désormais la trame de simulation du benchmark avec pas fixe. Le changement de focus n'interrompt plus sa trajectoire automatisée.

Les traces antérieures contiennent un lancement avec une ancienne bibliothèque, un essai interrompu par `VK_ERROR_DEVICE_LOST` pendant la mise au point de la disposition CPU/GPU, et des captures avec une ancienne table après un chargement fractionné. Ces mesures servent au diagnostic. Les essais de performance et de fidélité ci-dessous commencent après les corrections correspondantes.

## Protocole et comparaison avec AMD

RX 9070, Ryzen 9 7900X, 3840 × 2160 native, Vulkan, sans upscaling, Frame Generation ni VSync. Le quartier humide procédural comprend flaques, surfaces métalliques, vitrages, émission colorée, végétation et véhicules mobiles, et un personnage glTF. Un panneau se trouve derrière la caméra durant le plan de test. La trajectoire rapide utilise le même quartier à 2,5 fois la cadence de simulation. Le quartier humide reste une scène de jour. Les ombres sont fixées à 40 rayons pour les comparaisons principales.

Le pilote **26.20.25.01 LLPC** a servi aux premiers essais et au diagnostic hors écran. Pour la validation après correction, Windows et les exports Cauldron ont indiqué **26.11.2 LLPC**. Les deux ensembles sont conservés séparément. Sous 26.11.2, Cauldron signale l'absence de `VK_AMDX_multi_level_acceleration_structure`. Les demandes de modes `native` et `adaptive` ont rendu avec **zéro instance MDLAS**. Elles vérifient le repli classique. La reconstruction des matériaux à travers un MDLAS natif reste à confirmer avec le pilote expérimental. Les anomalies historiques de la passe d'éclairage (+14,6 % en hybride et +20,3 % en MDLAS) et la transition ponctuelle de 16,57 à 20,96 ms GPU restent ouvertes.

L'échantillonnage GGX VNDF, le parcours SSSR hiérarchique, la validation de visibilité SSSR et les trois passes de Denoiser proviennent d'AMD. L'exemple AMD comporte notamment une classification et un contrôle par historique propres à HSR, des files spécialisées, de la réutilisation de couleur rééclairée et une voie différée pour les matériaux. Le port Cauldron réutilise le G-buffer, utilise une classification plus simple et reconstruit sa propre lumière matérielle. Un témoin de l'exécutable AMD 2.1 sous Vulkan sur le quartier dense précédent existait déjà. À 4K, sur 80 trames et sous 26.20.25.01, il rapportait **36,12 FPS**, **6,60 ms** pour le bloc HSR, **2,50 ms** de profondeur et **1,04 ms** de Denoiser. La scène, le pilote et le protocole de cet export diffèrent du quartier humide. Le témoin à deux files et le filtre AMD portés servent aux comparaisons appariées. [AMD Hybrid Reflections](https://gpuopen.com/manuals/fidelityfx_sdk/samples/hybrid-reflections/), [AMD SSSR](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/stochastic-screen-space-reflections/), [AMD FidelityFX Denoiser](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/denoiser/)

## Mesures courtes appariées

Adrenalin 26.11.2. Temps GPU et CPU médians. VRAM au pic de la mesure Vulkan, en Mio. À 60 trames, le 1 % low reflète la trame la plus lente. Écart sur la dernière capture à 4K, face au RT direct à un rayon et à phase stochastique identique.

| Variante | GPU ms | CPU ms | FPS | 1 % low | VRAM Mio | RGB > 2 |
|---|---:|---:|---:|---:|---:|---:|
| RT direct, 1 rayon | 36,92 | 39,76 | 24,69 | 20,60 | 2 253 | Réf. |
| HSR deux files | 39,88 | 42,97 | 22,58 | 18,20 | 2 057 | 0,02456 % |
| HSR fusionné | 38,20 | 40,77 | 23,92 | 18,38 | 2 190 | 0,02456 % |
| HSR strict | 38,50 | 40,43 | 24,16 | 19,66 | 2 197 | 0,01699 % |
| HSR sélectif | 38,41 | 42,51 | 23,23 | 19,55 | 2 195 | 0,01393 % |
| HSR strict + filtre AMD 2D | 43,51 | 44,77 | 21,53 | 16,43 | 2 610 | 70,09861 % |

La fusion retire une allocation de file proportionnelle au nombre de pixels, soit **31,64 Mio** à 4K. Le pic VRAM du processus varie aussi avec les autres allocations et ne représente pas ce seul changement. Le chemin écran strict et le routage selon le poids spéculaire réduisent l'écart sur la trame mesurée, avec un coût GPU supérieur au direct.

### Coût des passes

Sur les deux files nominales, la classification et l'effacement coûtent **0,147 ms**, la profondeur **0,032 ms**, et les préparations indirectes **environ 0,002 ms chacune**. Parcours, validation et éclairage écran prennent **4,52 ms**. Intersection et éclairage matériels prennent **3,65 ms**, contre **4,99 ms** en RT direct. La fusion ramène le bloc combiné à **7,04 ms**. Le parcours écran reste le principal obstacle à la rentabilité. Le coût médian par regroupement inclut ses dépendances et barrières. Les temps individuels pour la génération des directions, les calculs de validation, le parcours seul et l'éclairage seul restent indisponibles.

Après correction des historiques, le Denoiser AMD couvre le plein écran. Sur la série appariée de mise au point, son coût mesuré est **2,58 ms**. La reprojection coûte **0,71 ms**, le préfiltre **0,86 ms**, la résolution temporelle **0,60 ms**, et les copies groupées sous le marqueur SDK `Copy to output` **0,35 ms**. Ce marqueur agrège la copie de radiance et celles des historiques. Les températures et fréquences GPU n'ont pas été enregistrées. Les chiffres courts sont sensibles à la charge CPU et à l'état du GPU.

### Requêtes et reconstruction hors écran

Sur la trame instrumentée 30, les contrôles du port corrigé comptent **6 859 866** pixels éligibles. Le direct émet autant de requêtes et trouve **6 298 384** surfaces valides, dont **3 897 286** hors champ. Le mode sélectif accepte **444 622** intersections écran et évite **6,48 %** des requêtes. Le mode strict avec filtre en accepte **509 668** et évite **7,43 %**. Dans les deux cas, **3 897 257** intersections matérielles hors champ sont rapportées. Les temps des parcours instrumentés sont exclus des comparaisons de performance.

Dans le diagnostic final avec séquence animée, HSR à deux files, HSR à parcours court et filtre fusionné économisent respectivement **569 817**, **35 880** et **509 210** requêtes sur **6 859 865** pixels actifs, soit **8,31 %**, **0,52 %** et **7,42 %**. Limiter le parcours réduit le travail écran au prix d'un recours plus fréquent au matériel.

### Fidélité et stabilité temporelle

Le seuil de **0,10 %** des pixels à plus de deux niveaux RGB reste inchangé. Pour la référence à 32 rayons, les différences de 16 à 32 rayons atteignent encore **45,49 %**, malgré un SSIM luminance de **0,99708**. La référence reste bruitée au regard du seuil strict et sert de repère multisample. Le RT à 32 rayons coûte **154,20 ms** GPU avec un bloc matériel de **123,56 ms**.

Comparé à cette référence, le filtre fait passer le PSNR du contrôle à un rayon de **18,94 à 29,13 dB**, le SSIM luminance de **0,96224 à 0,97542** et l'écart RGB de **72,92 à 59,53 %**. Sur le rectangle réfléchissant testé, l'écart RGB passe de **85,05 à 76,05 %**. Le reflet du véhicule et les lignes claires du bâtiment restent reconnaissables. La capture filtrée conserve du grain et des différences de contour par rapport au direct à 32 rayons. Le PSNR et le SSIM ne démontrent pas l'équivalence. Le résidu de variation de luminance entre deux trames adjacentes, face au direct à un rayon, est **0,0965 niveau** pour le HSR strict et **3,9637 niveaux** pour le filtre AMD. Cette paire ne suffit pas pour isoler les défauts de disocclusion, de ghosting ou de convergence temporelle.

### Trajectoire rapide et ombres optimisées

| Série 60 trames | Variante | GPU ms | FPS | 1 % low | RGB > 2 |
|---|---|---:|---:|---:|---:|
| Vitesse ×2,5 | RT direct | 35,05 | 25,83 | 20,71 | Réf. |
| Vitesse ×2,5 | HSR fusionné | 39,02 | 23,16 | 17,00 | 0,41731 % |
| Vitesse ×2,5 | HSR strict + filtre AMD 2D | 42,71 | 21,83 | 16,41 | 36,40826 % |
| Ombres huit taps + seize rayons initiaux | RT direct | 36,27 | 25,93 | 21,14 | Réf. |
| Ombres huit taps + seize rayons initiaux | HSR fusionné | 39,95 | 22,60 | 18,72 | 0,02456 % |
| Ombres huit taps + seize rayons initiaux | HSR strict + filtre AMD 2D | 44,54 | 20,70 | 17,05 | 70,09851 % |

Le benchmark confirme l'exécution conjointement avec les optimisations d'ombres. Le HSR fusionné échoue au seuil sur la trajectoire accélérée. La série combinée mesure le coût des réflexions à ombres identiques, et les chiffres GPU de ses variantes se comparent à son propre contrôle direct.

### Sélection des optimisations

Sur une seconde série de 60 trames, la fusion simple passe de **34,46 à 34,18 ms** face aux deux files, avec zéro pixel au-delà de deux niveaux RGB. Avec le même filtre AMD, les deux dispatchs séparés et la fusion donnent respectivement **38,06 et 36,77 ms GPU**. L'écart RGB entre leurs captures est sous deux niveaux partout. Les FPS moyens passent cependant de **25,22 à 24,06**. Le gain GPU du filtre fusionné reste un résultat court et le profil filtré échoue à la comparaison absolue de qualité.

Le parcours limité à douze itérations atteint **32,325 ms** face à **32,332 ms** pour le RT direct, avec **0,00312 %** des pixels au-delà de deux niveaux RGB sur la capture. L'écart GPU de **0,007 ms** est trop petit pour conclure à un gain. Ce profil a été retenu pour une répétition parce que le seuil image est passé et que son coût est proche du direct.

### Validation de 600 trames

| Ordre | Variante | GPU ms | CPU ms | FPS | 1 % low | VRAM Mio | RGB > 2 |
|---|---|---:|---:|---:|---:|---:|---:|
| Aller | RT direct | 33,108 | 33,20 | 28,42 | 20,32 | 2 200 | Réf. |
| Aller | HSR parcours court | 33,426 | 33,55 | 27,94 | 20,24 | 2 264 | 0,01366 % |
| Retour | RT direct | 33,450 | 33,71 | 29,71 | 23,30 | 2 275 | Réf. |
| Retour | HSR parcours court | 33,408 | 33,40 | 27,50 | 20,46 | 2 270 | 0,01366 % |

La capture de simulation 633 passe le seuil dans les deux séries, avec **62,79 dB** de PSNR et **0,999997** de SSIM luminance. Le delta GPU change de signe, de **+0,319 à −0,043 ms**, et les FPS baissent dans les deux ordres. Aucun gain global à qualité équivalente n'est validé. L'essai initial du témoin en ordre retour s'est arrêté avec seulement 571 trames. La reprise a réutilisé l'essai HSR complet et relancé le seul témoin. La répétition du lot d'optimisation court a réutilisé les **six cas valides sur six** sans lancer Cauldron. Les tokens économisés n'ont pas été mesurés.

## Limites de transférabilité

Les files compactées par vagues, le dispatch 2D du filtre, la reconstruction hors champ à partir des métadonnées des triangles et le protocole d'alignement sont réutilisables. L'intégration dans un autre moteur demande une convention commune pour les identifiants de primitives, les normales, les formats d'historique et la reprojection. Le port courant ne reconstruit pas les cartes normales ou les samplers par matériau hors écran. Les normales hors champ du personnage proviennent de sa pose de repos, les objets alpha non présents dans le BLAS sont omis et l'éclairage réfléchi réutilise les ombres raster. Les chemins écran et matériel peuvent donc légitimement diverger sur les matériaux émissifs ou animés. La synchronisation globale de la table au changement de contenu doit aussi être évaluée avant un usage en streaming intensif.
