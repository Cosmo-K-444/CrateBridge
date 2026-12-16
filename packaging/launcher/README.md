# packaging/launcher

Placeholder for MPC 3.11 launcher packaging.
See [Official SDK](../../docs/OFFICIAL-SDK.md) first.

Planned layout:

```text
Launchers/
  CrateBridge/
    launcher.json
    button.png        (optional, 70x70)
    run.sh            (POSIX sh entry script)
    ... supervisor, watchdog, restore, and app files ...
```

Rules:

- `launcher.json` carries `name` plus `file`, or `file32` and
  `file64` for separate architecture entries.
- Mode menu rescans launchers on open. No restart needed for changes.
- Launcher is headless while MPC runs. It starts the supervisor,
  which warns about unsaved work, stops or suspends MPC only by
  the documented route, then runs the full-screen takeover UI.
- Entry script logs before real work, handles read-only drive
  fallback, enforces single instance, and arms the watchdog.
- Clean exit restores MPC. Crash or hang watchdog restores MPC.
  Restore is idempotent. No stranded black screen.
- LVGL is the chosen framework. No planned fallback and no
  silent framework switch. Framework
  licence, aarch64 static packaging, display and input backends
  verified before UI coding.
- `HOME` and `USER` are unset. Use explicit paths and
  `AZ0X_SCRIPT_SRCDIR`.
- Crash is silent in MPC. Watchdog restore, status file, logs, and
  next-start health display must make failure visible.
- No credentials or tokens in logs, status, or package files.

Package must not assume a fixed local drive letter/path. Discover internal, SD, USB/external, and NVMe-if-present at runtime; handle absent/read-only/unmounted drives and log fallback without writing to a removed drive.
