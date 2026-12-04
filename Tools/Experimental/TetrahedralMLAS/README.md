# RT-MLAS et cages tétraédriques

Le prototype réutilise le [Playground AMD](https://github.com/GPUOpen-LibrariesAndSDKs/AccelerationStructurePlayground) et un premier patch qui établit la base `7ad114ff945817c933a50e24b1a104be5e37f939`. Le matérialiseur applique ensuite automatiquement le patch des cages. Le code Cauldron reste hors du banc.

## Reproduire sur Windows

Depuis la racine d’Adaptive Ray Tracing, suivre la [procédure des dépendances officielles et de compilation](../../../docs/DEPENDENCIES.md#build-playground). Définir `$external` sur le dossier de matérialisation, `$scratch` sur un dossier de travail et `$amdPackage` sur le dossier `WT6A_INF` du pilote expérimental AMD. La configuration par défaut construit le Playground sans FSR.

```powershell
$tools = (Resolve-Path Tools/Experimental/TetrahedralMLAS).Path
$build = Join-Path $external 'playground-build'
$scenes = Join-Path $scratch 'scenes'

python -m pip install numpy pillow
python "$tools/generate_scene.py" $scenes --count 100 --count 1000
$bench = @('--executable', "$build/RelWithDebInfo/AccelerationStructurePlayground.exe",
           '--scenes', $scenes, '--icd', "$amdPackage/amdvlk/amd-vulkan64.json",
           '--icd-extra-path', "$amdPackage/B026804")
$count = 100
python "$tools/benchmark.py" @bench --count $count --output "$scratch/results$count"
python "$tools/benchmark.py" @bench --count $count --output "$scratch/captures$count" --capture
python "$tools/compare.py" --count $count --results "$scratch/results$count" `
    --captures "$scratch/captures$count" --output "$scratch/summary"
```

Rejouer les trois dernières commandes avec `$count = 1000` pour le deuxième palier. Le pilote expérimental était sélectionné par processus à partir du package installé, avec les couches implicites désactivées. Le script exige une RX 9070, le pilote 26.20.25.01 et le nombre attendu de MDLAS avant de garder une mesure. Les poses répétées partagent dix groupes d’animation, y compris dans les chemins classiques.

## Représentation

Le générateur découpe hors ligne les triangles d’une plante dans une grille de tétraèdres conformes et vérifie la conservation de leur aire. Il garde chaque partition sous forme de mini-maillage statique. Les quatre contrôles d’un tétraèdre sont des nœuds de translation frères dans le glTF. Le champ `extras.tetrahedralControls` les relie à son mini-maillage. Au chargement, le Playground initialise l’inverse de la base au repos. Par pose, il transforme la base animée en une matrice affine d’instance. Les fichiers de cages emploient cette convention du prototype. Les animations des contrôles et les maillages skinnés utilisent les canaux glTF usuels.

Le maillage de référence fusionne les mêmes triangles en un seul maillage indexé. Ses poids barycentriques font reproduire au skinning GPU la même géométrie déformée que les matrices d’instance. La référence a un BLAS par pose distincte et utilise les refits du Playground. Les BLAS de cages restent statiques et partagés. Avec MDLAS, un MDLAS regroupe les partitions d’une pose ou encapsule le BLAS conventionnel de la même pose. Les TLAS et MDLAS sont reconstruits dans le code existant.

Les JSON conservent les observations par trame. Les temps de rendu et de déformation utilisent les marqueurs GPU Vulkan. Le dispatch RT comprend l’intersection et l’éclairage. Le temps CPU mur comprend l’attente de file, avec un compteur séparé pour l’évaluation de la pose. L’estimation de mémoire locale est relevée après vidage de la file. Les captures échantillonnent trois poses, dont deux trames consécutives.
