# Experimental benchmarks

Author-reported results; raw logs and independent reproduction pending. RX 9070, Ryzen 9 7900X, Windows 11.

## RT-MLAS: 10,000 pendulums
| Method | AS memory (MiB) | GPU (ms) | Build/refit (ms) |
|---|---:|---:|---:|
| Component BLAS | 47.17 | 1.039 | 0.817 |
| Grouped BLAS | 11.55 | 0.939 | 0.469 |
| Native MDLAS | 3.62 | 0.599 | 0.296 |

Dense urban scene: hybrid AS memory 1,393,564 bytes versus 4,414,208 bytes classical TLAS. At 40 rays, RT lighting costs 11.34 ms classical, 13.00 ms hybrid and 13.64 ms native MDLAS.

## Adaptive shadows
4K native, 600 frames, reflections off.
| Configuration | GPU ms | FPS | 1% low |
|---|---:|---:|---:|
| Direct | 18.978 | 53.65 | 38.70 |
| Classifier | 16.487 | 59.22 | 45.26 |
| Combined | 14.680 | 66.73 | 50.11 |

Reverse-order campaign: 18.854 / 16.110 / 14.163 ms respectively. Combined FPS 67.76 versus 54.14 direct.
Logical queries on first directional light: 90,004,400 direct; 23,540,600 classifier; 38,115,704 ASR; 11,863,256 combined.
Combined luminance SSIM 0.99970; main capture 0.06278% pixels exceeding two RGB levels.

## Methodology and caveats
Screen configurations at 60–120 frames, validate at 240–300, and run final campaigns at 600–1200 frames in both orders. Record negative results. One hybrid regression increased GPU time from 16.57 to 20.96 ms. Gains across separate tests are not additive. Logical queries are not hardware traversal counters.

## Phase-one full-pipeline validation

The historical component studies below use their own controls. The matched current comparison enables the optimized shadows and HSR together and tests corrected classic-refit against the experimental one-TLAS hybrid assembly. See [settings, timings and reproduction](cauldron/phase-one-validation.md).
