# ADR 0002: In-App GitHub Releases Updater

- **Status:** Accepted
- **Date:** 2026-12-31

## Context

CrateBridge runs on standalone MPC hardware where updating via SCP or manually removing the SD card adds friction, especially once the user is running overlay mode alongside an active `acvs` project. At the same time, blind auto-restarts or replacing preloaded `.so` add-ins (`libcratebridge_dispswap.so`, `libcratebridge_audio.so`, `libcratebridge_vfs.so`, `cb_restore.so`) while `acvs` is live risks crashing or wiping the open MPC project.

## Decision

We implement a staged, fail-closed release updater backed by strict SemVer GitHub Releases and `run.sh` swap/rollback:

1. **Single version source:** `CRATEBRIDGE_VERSION` is injected from CMake (and tag builds) into `cratebridge`, `HealthStatus::version`, `--version`, and a packaged `VERSION` file read by `run.sh`.
2. **Strict Stable Release filtering:** `AppUpdater` queries GitHub `/repos/Cosmo-K-444/CrateBridge/releases?per_page=15`, selects the first non-draft, non-prerelease entry whose `tag_name` strictly matches `^v\d+\.\d+\.\d+$` (ignoring asset tags like `models-v1`), locates `CrateBridge-mpc-arm64.zip`, requires non-zero byte size, enforces HTTPS URLs on `github.com`, `objects.githubusercontent.com`, or `release-assets.githubusercontent.com`, and **fails closed** unless a valid 64-hex `sha256:` `digest` is present.
3. **Free-space and staged verification:** Before downloading into `<launcher_dir>/.update/`, `statvfs()` verifies at least `2.5x` the archive size is available on both the launcher drive and `/tmp`. Downloads stream over `libcurl.so.4` (`ca-certificates.crt`) -> `curl` fallback, verify byte size and SHA-256, and extract via BusyBox `unzip -o` into `.update/stage/` before writing `.update/apply.ready`.
4. **Co-resident safe swap & automatic rollback:** When CrateBridge exits with `rc=42`, `run.sh` backs up the existing launcher files (preserving `cratebridge-settings.json`, `cratebridge-tags.json`, `cratebridge.log`, `models/`, `screenshots/`, and vault files) into `.update/backup/` and hashes staged `.so` and `cratebridge-daemon` files via `sha256sum`:
   - If only `cratebridge` or shell scripts changed, `run.sh` swaps and relaunches without restarting `cratebridge-daemon` or touching `acvs`.
   - If `cratebridge-daemon` changed, `cratebridge-daemon.service` is restarted cleanly.
   - If any preloaded `.so` changed, updated `.so` files are staged cleanly without stopping `acvs`, and UI surfaces `"Restart MPC required"`.
   - `verify.pending` is cleared only after the updated `cratebridge` reaches healthy initialization; otherwise the next `run.sh` invocation automatically restores `.update/backup/`.
5. **User controls & Web Installer parity:** **Settings** exposes version/update status, `Check Now`, `Update Now` / `Restart to Apply`, `Update Notifications` (default ON), and `Auto-Update` (default OFF). Tag pushes `v*.*.*` publish both the GitHub Release and the `gh-pages` Web Installer bundle (`docs/installer/*`, `latest.json`, `CrateBridge-mpc-arm64.zip`, `models/manifest.json`).

## Consequences

- **Positive:** Normal app updates apply safely over an active MPC session without project loss, and failed launches recover automatically via `.update/backup/`.
- **Positive:** Failing closed on missing `digest` prevents unverified binaries from ever being staged.
- **Trade-off:** Updating in-process `.so` add-ins defers loading until the next MPC/cold restart to guarantee zero mid-session `acvs` disruption.
