# Conservative dual-pipeline routing

The final experiment stopped at the CPU routing gate. A tighter conservative world-space bound avoided the classic TLAS for 3.83% of the archived close-view camera rays. All rays remained candidates for the AMDX TLAS. The earlier dual-pipeline GPU implementation was 0.521 ms slower than the single native path in this case. No new GPU timings were collected for compacted queues.

## What changed

The CPU prototype keeps the historical separation by placement at (x=0). It tests the ray segment against the closed world-space bounding boxes of each domain. A ray is enqueued once per domain regardless of how many boxes it intersects. The KHR result supplies the maximum distance for the AMDX queue when seeking the closest hit. Equality stays eligible and the test merge uses a stable primitive key after distance. For opaque binary shadow rays, an accepted KHR blocker eliminates the AMDX query. Reflection rays would be classified again after their origin, direction and segment are known. Their routing was not profiled.

The intended inline-query GPU contract uses a compacted list of original ray IDs and a `VkDispatchIndirectCommand` for each pipeline. With 64 threads per group, the dispatcher packs the active groups into a two-dimensional grid and respects the device's per-axis limits. It flattens the group index using the recorded X dimension and guards all lanes outside the queue count. The compute producer must make indirect arguments visible to indirect reads and entries visible to compute shader reads. An execution and memory dependency also covers closest-hit or shadow output before stage-two planning. The prototype calculates command dimensions and verifies the equivalent CPU scheduling. Pipeline integration, GPU barriers and material lookup are outside that verification. [Vulkan indirect dispatch](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdDispatchIndirect.html) · [Vulkan synchronization](https://docs.vulkan.org/spec/latest/chapters/synchronization.html)

## Results

| Test | Result |
|---|---:|
| Synthetic rays, including signed-zero directions, finite endpoints, overlapping boxes and coincident hits | 4,100 |
| Nearest-hit and opaque-shadow decisions differing from full triangle scan | 0 |
| Synthetic AMDX candidates with no first hit bound | 1,101 |
| Synthetic AMDX candidates after applying the KHR closest hit bound | 1,083 |
| Synthetic AMDX candidates after opaque-shadow early termination | 501 |
| Archived near-camera rays, 3,840 × 2,160 | 8,294,400 |
| KHR and AMDX candidates | 7,976,623 and 8,294,400 |
| Rays eligible for both | 96.168777% |

The archived near-camera replay uses 4,096 Newton's cradle placements in the actual 64 × 64 grid and a conservative all-pose radius of 26.37 units based on the archived 26.36564-unit bound. The camera is inside the AMDX box. This domain remains eligible for any nonempty segment starting at the camera, even after the first closest hit shortens the segment. This replay counts broad-phase candidates and does not simulate the geometry or actual hit distances of the archived scene.

The two theoretical queues contain 16,271,023 IDs. One write and one read per uint32 ID account for 124.14 MiB of logical accesses per 4K frame before counters, ray state and results, with no inference about physical VRAM traffic. A full-screen AMDX pass could avoid its identity queue, but the tested bounds still eliminate none of its ray queries. The archived RX 9070 result for the close case was 3.328 → 3.849 ms GPU and 3.075 → 3.425 ms dispatch when switching from one native TLAS to two. The small number of excluded rays on this fixture did not justify integrating another GPU variant. This is a decision about the observed overlap and available implementation budget. Finer spatial bounds, different scenes and secondary-ray hit rates were not established by this prototype. [Archived dual-pipeline measurements](https://github.com/daIetra/Adaptive-Ray-Tracing/blob/d32460a8f244ffe4ec0c916ee9e70f111512e188/docs/cauldron/rt-mlas-near.md#4-pipelines-sp%C3%A9cialis%C3%A9s)

## Reproduce

Run `python dual_queue_probe.py --output dual_queue_probe.json` with NumPy. The script reconstructs the archived placement grid from its parameters. Pass `--archived-near-scene <path-to-near_dense.gltf>` to verify its placements against the saved glTF. The regression gate is CPU-only and independent of the installed driver and the Playground build.
