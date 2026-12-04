# AGENTS.md

Repository-local execution rules for the `fcitx5-chinese-addons` fork.

`fusion-controller` is the canonical authority for cross-project requirements,
accepted decisions, roadmap, architecture, branch policy and the engineering rules
in its `AGENTS.md` (including its Documentation Reconciliation rule). This file
holds repository-local rules only; branch governance is not restated here.

This repository is the shared engine for both product lines (`fcitx5-android` and
`fusion-windows`); the controller's shared-engine rule applies.

## Workspace artifact lifecycle

Choose storage by artifact lifecycle, not historical habit:

- `~/worktmp/fcitx5-chinese-addons/<task>/` is durable recovery storage for
  CHECKLIST/recovery state and important evidence, diffs, reports, results, or
  release material that must survive interruption. It is not a permanent
  evidence repository or a replacement for Git, PRs, or project documents.
- `/tmp/fcitx5-chinese-addons/<task>/` is disposable/regenerable scratch for
  builds, extraction, inspection copies, intermediate files, and diagnostics.
- `/dev/shm/fcitx5-chinese-addons/<task>/` is only explicit, small,
  short-lived, fully-disposable RAM-backed scratch; it is not the default.
- Git, commits, PRs, and accepted repository documentation are the durable
  authority and normal review handoff. Historical evidence is not rewritten.
