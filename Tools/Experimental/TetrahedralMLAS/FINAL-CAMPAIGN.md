# Large vegetation workloads

This branch extends the [modular build](../../../docs/DEPENDENCIES.md) with an experimental Playground patch. The materializer applies the official Playground overlay and cage patch in order. Use the resulting Playground executable with FSR disabled. Install NumPy and Pillow to generate the fixtures and inspect captures.

```powershell
$tools = (Resolve-Path Tools/Experimental/TetrahedralMLAS).Path
$scenes = Join-Path $scratch 'scale-scenes'
python "$tools/scale_scene.py" $scenes --count 1000 --count 5000 --count 10000 --count 25000 --poses 128
$common = @('--executable', $playgroundExe, '--scenes', $scenes)
python "$tools/final_campaign.py" @common --output "$scratch/khr" --expect-driver 26.11.2 `
    --count 1000 --count 25000 --mode classic-skin --mode classic-uncut --mode classic-cage `
    --resolution 1080p --resolution 1440p --resolution 4k --instance-refit
```

Set `$scratch` and `$playgroundExe` to an external scratch directory and the absolute path to the freshly built Playground. The experiment selects distance LOD from the supplied camera at generation time. The three tiers contain 36, 24 and 12 tetrahedra and use progressively simpler meshes. A camera relocation can generate a different LOD snapshot. Each snapshot holds LOD topology fixed during its run. In clustered mode, each spatial cell can become one leaf MDLAS. A flat TLAS is the conventional reference. For each tier, `--poses` caps the number of phase offsets eligible for reuse. The fixture retains the same phase offsets, plants and camera across paths. The optional uncut control animates the original vertices with cage-derived weights and has different triangle topology across cell boundaries.

The runner's cache fingerprints the executable, SPIR-V, scene bundle, driver expectation and arguments. With an explicit ICD, it also fingerprints the ICD manifest and library. For runs using the system ICD, set `ART_WINDOWS_DISPLAY_DRIVER` to the active Windows display-driver version and record its configuration in the report. The runner checks actual device, Vulkan driver, resolution, headless feature settings and hierarchy counts. Its 12 GiB local-memory gate runs after each measured process. Keep a bounded pose pool during ramp-up. A failed gate does not write cache data.

## Optional RT-MLAS test

Run first as a CPU hierarchy plan to inspect counts and topology. Remove `--plan-only` only with the experimental extension active. Pass the exact compatible manifest and dependent DLL directory. For CPU-only planning, `--expect-driver` is part of the cache key and no physical driver is accessed.

```powershell
python "$tools/final_campaign.py" @common --output "$scratch/plan" --expect-driver 26.20.25.01 `
    --count 1000 --mode mlas-skin --mode mlas-cage --resolution 1080p --plan-only --one-order
python "$tools/final_campaign.py" @common --output "$scratch/mlas" --expect-driver 26.20.25.01 `
    --icd $icdManifest --icd-extra-path $icdDllDirectory --count 1000 `
    --mode classic-skin --mode mlas-skin --mode classic-cage --mode mlas-cage `
    --resolution 1080p --instance-refit
```

The `--instance-refit` path uses the same fixed instance order and references until the plan is recreated. It allocates both build/update scratch requirements, rebuilds every 64 frames and records instance refits otherwise. A leaf MDLAS referencing only static BLAS children can reuse its last contents when its complete instance descriptions are byte-identical. An animated BLAS or a nested MDLAS can change bounds behind an unchanged reference, so these children disable that skip. TLAS still refreshes after child changes. The optional stepped far-tier workload uses `--far-rate 15` at scene generation to exercise stable pose intervals. The standard KHR driver's TLAS was validated in the experiment. MDLAS refit and selective skipping in this patched Playground require an extension-enabled validation run.

Use the 4K phase-two capture procedure for like-for-like snapshots. Report phase-two experimental-driver measurements and final standard-driver measurements as separate series. The off-screen output contains GPU and CPU timings, with no presented FPS figures.
