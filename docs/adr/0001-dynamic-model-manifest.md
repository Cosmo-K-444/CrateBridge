# ADR 0001: Dynamic Model Manifest

- **Status:** Accepted
- **Date:** 2026-12-31

## Context

CrateBridge separates audio stems on-device using downloaded model weights and a shared inference runtime library. Previously, model entries, asset URLs, sizes, and checksums were designed to be compiled directly into the application binary. Publishing a new model, replacing a multi-file variant, or shipping an updated runtime revision would therefore require rebuilding and redistributing the entire application even when no runtime behavior changed.

At the same time, CrateBridge runs in a constrained offline-capable hardware environment where users must be able to keep using previously installed models reliably without risking broken updates, untrusted downloads, or silent loss of working assets.

## Decision

We adopt a remote dynamic Model Catalog driven by a versioned `manifest.json` file alongside immutable GitHub Release binaries:

1. **Separated manifest and binary hosting:** Host the mutable catalog at `https://raw.githubusercontent.com/Cosmo-K-444/CrateBridge/main/models/manifest.json`, while keeping immutable model weights and runtime binaries on GitHub Releases (`models-v1`, `models-v2`, ...).
2. **Explicit adapter and runtime gating:** Each Model Entry declares its required `adapter` identifier and an optional `min_runtime_version`. When an entry requires an adapter or runtime version not supported by the installed app, display `Update app` instead of allowing an incompatible download.
3. **Uniform multi-file asset layout:** Every Model Entry and Runtime Library declares a uniform `files[]` array (1 file for single-file models, 4 files for `spleeter_4stems`). Every file downloads to a `.part` temporary file, is SHA-256 verified against the manifest, and is atomically committed into place before the Model Entry is treated as an Installed Model.
4. **Non-destructive updates and removals:** When a Model Entry's `version` or any file `sha256` changes in the manifest, surface an `Update` action without overwriting the working Installed Model until the replacement passes verification. When an entry is removed from the remote catalog, keep any locally Installed Model usable and expose `Delete`.
5. **Async refresh with offline fallback:** Fetch the manifest asynchronously via system `curl` (5–8 s timeout) when opening **Stems -> Models** or tapping **Check Updates**. Persist successful responses to `CrateBridge/models/manifest-cache.json`. When offline or if fetching fails, fall back silently in order: `manifest-cache.json` -> built-in compiled table.
6. **Strict URL trust boundary and integrity check:** Accept download URLs only if they begin with `https://github.com/Cosmo-K-444/CrateBridge/releases/download/`. Reject any download that fails URL validation or whose computed SHA-256 does not match the manifest entry.

## Alternatives Considered

- **Compiled-in static model table only:** Simplest to implement, but requires a full application release for every catalog addition, checksum update, or new release tag.
- **Bundling model weights inside the application archive:** Eliminates download logic, but inflates archive size by hundreds of megabytes to over a gigabyte and forces unnecessary transfers on every app update.
- **Allowing arbitrary third-party mirror URLs in the manifest:** Slightly more flexible hosting, but expands the supply-chain and redirect attack surface beyond the repository's own GitHub Releases.
- **Destructive auto-updates and remote deletions:** Keeps local storage strictly aligned with the latest manifest, but risks breaking offline workflows or deleting working models users actively rely on.

## Consequences

- **Positive:** New compatible models, metadata fixes, and release revisions can roll out by editing `models/manifest.json` without rebuilding the application.
- **Positive:** Single-file and multi-file models share one download, verification, and atomic commit flow.
- **Positive:** Offline operation remains seamless and predictable, and installed models stay intact across manifest changes.
- **Positive:** The URL prefix allowlist and mandatory SHA-256 verification enforce a strict integrity boundary around all downloaded binaries.
- **Trade-off:** Introducing a brand-new `adapter` still requires an application update, mitigated cleanly by gating unsupported entries behind `Update app`.
