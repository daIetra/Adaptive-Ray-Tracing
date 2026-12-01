---
name: cauldron-vulkan-benchmarks
description: Run, resume, and compare Cauldron 2 Vulkan rendering studies on the RX 9070. Use for benchmark batches, image gates, profiling results, or experiment archives.
---

# Cauldron Vulkan Benchmarks

- Read [the session checkpoint](../../../docs/cauldron/session-reprise.md) for the latest validated profiles.
- For an end-to-end series, use `Run-CauldronWorkflow.ps1`. Read [the runbook](references/runbook.md) for arguments, cache validity, and capture alignment.
- Read the stage Markdown and only the JSON fields needed for the decision. Inspect raw logs on failures and zoomed captures at representative edges before calling quality equivalent.
- Start the runner once and use its final progress output or a bounded wait. Reuse the same output for interrupted work. Use a fresh output for an independent repetition.
