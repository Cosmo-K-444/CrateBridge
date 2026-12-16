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
    ... service files ...
```

Rules:

- `launcher.json` carries `name` plus `file`, or `file32` and
  `file64` for separate architecture entries.
- Mode menu rescans launchers on open. No restart needed for changes.
- Launcher is headless while MPC runs. It starts the service only.
- Entry script logs before real work, handles read-only drive
  fallback, enforces single instance, and provides a stop path.
- `HOME` and `USER` are unset. Use explicit paths and
  `AZ0X_SCRIPT_SRCDIR`.
- Crash is silent in MPC. Health must show in web UI or status file.
- No credentials or tokens in logs, status, or package files.
