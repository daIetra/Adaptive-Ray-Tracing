# Roadmap

- [x] Experimental native RT-MLAS, hybrid BLAS/MDLAS, static reuse
- [x] Optimized shadow classifier and adaptive shadow refinement in test scenes
- [x] Benchmark automation and caching
- [ ] Resolve HSR off-screen material evaluation and validation overhead
- [ ] Fix reflection denoiser coverage and temporal artifacts
- [ ] Reduce MDLAS traversal overhead and investigate hybrid regressions
- [ ] Optimize whole native pipeline: shared resources, barriers, redundant passes
- [ ] Stabilize FSR 4.1.2 and integrate frame generation
- [ ] Validate in real Vulkan games or engines with permission and suitable integration points
- [ ] Investigate DirectX 12 through existing open-source translation projects (e.g. VKD3D-Proton); no universal compatibility assumed
- [ ] Review dependency licenses, publish source and reproducible build instructions

Keep native, upscaled and generated-frame benchmarks separate.
