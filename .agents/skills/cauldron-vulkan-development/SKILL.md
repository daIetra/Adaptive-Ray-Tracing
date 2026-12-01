---
name: cauldron-vulkan-development
description: Navigate, build, and diagnose the Cauldron 2 Vulkan renderer and its FidelityFX shader variants. Use for code, shader compilation, bridge linking, or RDNA 4 profiling diagnosis.
---

# Cauldron Vulkan Development

- Read [the session checkpoint](../../../docs/cauldron/session-reprise.md) before resuming.
- For a code change, use [the architecture map](references/architecture.md) and inspect the nearest entry point and callers with Serena. Keep source, pinned SDK 1.1.4, and staged runtime distinct.
- For compilation or a Vulkan profiling failure, read [build and diagnosis](references/build-and-diagnosis.md). Inspect the failed job’s log first.
- For an end-to-end rendering comparison, use the `cauldron-vulkan-benchmarks` skill and its runner. Avoid recompiling stable bridges.
