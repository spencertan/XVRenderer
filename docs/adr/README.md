# Architecture Decision Records

The ADRs use [MADR 4.0](https://adr.github.io/madr/). To add a decision, copy `template.md` to `NNN-kebab-title.md`, use the next free number, and open a PR. When a decision changes, write a new ADR that supersedes the old one. Do not rewrite accepted ADRs.

| ADR | Title | Status |
|---|---|---|
| [001](001-multi-backend-rhi-architecture.md) | Multi-backend RHI architecture | Proposed |
| [002](002-clean-break-legacy-renderer-removal.md) | Clean-break removal of the legacy renderer scaffold & Null RHI bring-up | Proposed |
| [003](003-vulkan-1-3-baseline-and-platform-matrix.md) | Vulkan 1.3 baseline, extensions & platform support matrix | Proposed |
| [004](004-gpu-memory-uploads-and-frame-sync.md) | GPU memory (VMA), staging/upload rings & frames-in-flight synchronisation | Proposed |
| [005](005-shading-language-and-binding-model.md) | Shading language (Slang), SPIR-V workflow & resource binding model | Proposed |

Background: [Codebase audit](../audit/CODEBASE_AUDIT.md) · [Reference architecture research](../research/RHI_REFERENCE_ARCHITECTURE.md) · [Playbook](../VULKAN_RHI_PLAYBOOK.md)
