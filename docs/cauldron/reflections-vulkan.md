# Hybrid Stochastic Reflections sous Vulkan

L'étude utilise les shaders de parcours hiérarchique SSSR et d'échantillonnage GGX VNDF du SDK FidelityFX 1.1.4. Cauldron construit les files de pixels par vagues, exécute les requêtes matérielles sur la structure d'accélération active et applique son éclairage aux intersections hors champ. Le port conserve la couche de liaison Vulkan séparée pour le Reflection Denoiser 1.1.4.

## Préparation

Depuis le dossier racine du projet, suivre le [guide de compilation Vulkan](../../.agents/skills/cauldron-vulkan-development/SKILL.md) et le [protocole de mesure](../../.agents/skills/cauldron-vulkan-benchmarks/references/runbook.md). Utiliser un dossier binaire dédié avec les DLL DXC et le bridge d'ombres déjà validés. Le script de compilation construit d'abord la bibliothèque Cauldron que le projet Release lie, puis l'exécutable dans le dossier dédié.

Pour le filtre 2D, utiliser une copie de travail distincte de FidelityFX SDK 1.1.4 (`c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`). Appliquer `prepare_reflection_denoiser.py <checkout>` avant de compiler le backend Vulkan et relier le bridge `CauldronFidelityFXReflectionVulkan` avec `-DFFX_REFLECTION_2D_TILES=ON`. Pour le témoin AMD 1D, utiliser les shaders du SDK intact et laisser cette option à `OFF`. Les DLL ont une ABI distincte des premières versions du bridge. Le shader de classification prépare profondeur R32 float et rugosité R8 UNORM pour les copies d'historique, et le bridge transmet le format natif des normales.

La scène urbaine reproductible s'obtient avec `generate_rt_district.py <répertoire> --reflection-stress --grid 14 --detail 5 --additional-lights 1`. Le quartier peut être accompagné du personnage Cesium Man distribué par le projet [glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CesiumMan).

## Études

`Run-HsrStudy.ps1` réemploie le verrou, les empreintes, les mesures et la gestion des échecs du workflow d'ombres. Indiquer `-BinaryDir`, `-Scene`, `-Bridge` et `-Output`. La comparaison initiale tient les ombres à 40 rayons et rend en 3840 × 2160 native. Ajouter `-CombinedShadows` pour activer le profil existant de huit taps et seize rayons initiaux. Choisir `-Layouts classic,native,adaptive` pour couvrir les structures d'accélération, et `-MotionScale 2.5` pour la trajectoire rapide.

| Mode | Usage |
|---|---|
| `legacy-hybrid` | Reproduction du port initial avec relecture à l'écran |
| `queued-direct` | Contrôle RT avec le même échantillonnage et les mêmes matériaux. `-Samples` règle le budget de 1 à 32 |
| `queued` | File primaire SSR et file matérielle des rejets |
| `guarded` | Validation plus stricte des bords et de la distance à la droite du rayon |
| `fused` | Un dispatch pour les intersections et une file de pixels. Validation nominale |
| `selective` | Fusion et validation stricte. La rugosité et le poids spéculaire peuvent déclencher directement le RT |
| `short-march` | Fusion et validation stricte. Le parcours écran se limite à 12 itérations avant le repli |
| `filtered` | Témoin avec bridge AMD 1D. Limite de 65 535 tuiles dans le port Vulkan |
| `filtered-2d`, `filtered-guarded` | Filtres spatiaux et temporels AMD avec dispatch 2D, validation écran nominale ou stricte et bridge 2D |
| `filtered-fused` | Même validation et filtre que `filtered-guarded`, avec fusion du parcours écran et du recours matériel |

Utiliser `-DenoiserBridge <DLL>` pour les modes filtrés. Comparer les trajectoires filtrées et directes avec `-AnimateSamples` pour faire varier la séquence GGX à la même cadence. Pour compter les requêtes, lancer un essai séparé avec `-Frames 32 -SurveyFrame 30 -NoCapture`. Les compteurs de diagnostic perturbent le pipeline et leurs temps GPU sont exclus. `report_hsr_study.py --reference <cas> --case <cas> [<cas> …] --roi <x0> <y0> <x1> <y1> --output <rapport.json>` donne les temps médians, l'écart RGB, le PSNR et le SSIM. `--previous-reference` et `--previous-case` comparent les variations de luminance de deux captures consécutives. Le rapport sépare les pilotes. Pour diagnostiquer une autre installation, passer explicitement `--driver` avec sa version. Appliquer le seuil RGB de 0,10 % sur plusieurs trames avant d'engager une validation longue en ordre aller puis retour.

Exemple PowerShell depuis la racine du dépôt, après avoir défini les chemins de la scène, des bridges et du runtime.

```powershell
$tools = './Samples/Upscalers/FidelityFX_FSR/vk'
$common = @{ BinaryDir = $runtime; Scene = @($district, $character); Bridge = $shadowBridge }
& "$tools/Build-CauldronVulkan.ps1" -BinaryDir $runtime -Output ./build-hsr
& "$tools/Run-HsrStudy.ps1" @common -Output ./hsr-60 -Modes queued-direct,queued,fused,short-march,filtered-guarded,filtered-fused `
    -Frames 60 -AnimateSamples -DenoiserBridge $reflectionBridge
& "$tools/Run-HsrStudy.ps1" @common -Output ./hsr-600-aller -Modes queued-direct,short-march -Frames 600 -AnimateSamples
& "$tools/Run-HsrStudy.ps1" @common -Output ./hsr-600-retour -Modes queued-direct,short-march -Frames 600 -AnimateSamples -Reverse
```

Le rapport historique compare à 26.11.2 avec `--driver 26.11.2`. Pour l'étude 26.20.25.01, la valeur par défaut du rapport suffit. Examiner la présence de l'extension et les compteurs d'instances pour distinguer le MDLAS de son repli.

## Limites du port

Le calcul hors champ prend en compte les facteurs et textures glTF de couleur, métal-rugosité et émission, ainsi que l'éclairage direct et l'IBL. Le chemin écran utilise les données du G-buffer disponible, sans émission ni correspondance exacte des normales avec les normales de la géométrie RT. Les normales hors champ de géométrie skinnée proviennent du maillage de repos. Les matériaux alpha exclus du BLAS restent exclus ici. L'éclairage réfléchi utilise les ombres raster et aucune récursion. Les cartes de normales et les samplers par matériau ne sont pas reconstruits hors champ.

La migration des SRV partagées attend la fin des usages Vulkan en vol au changement de contenu. Ce coût doit être réévalué en streaming intensif. La fusion mesure le coût SSR et matériel ensemble. Les passes séparées mesurent chacune la validation ou les intersections avec leur éclairage, et les temps de passage incluent les barrières associées.
