# src/ui

Full-screen takeover UI for the MPC touchscreen.

- LVGL is the chosen framework. No planned fallback and no
  silent framework switch. Verify LVGL licence, aarch64 static
  packaging, display backend, and input backend. If LVGL cannot
  work, report evidence as unknown or blocked.
- Touch first. Pads, buttons, and encoder only where proven.
- Web UI optional debug or admin only, if trivial. Not main UI.
- No plugin touchscreen UI.

See [Architecture](../../docs/ARCHITECTURE.md),
[UX](../../docs/UX.md), and [Decisions](../../docs/DECISIONS.md) D6.

Source picker and browse/search/preview/import/kit UI must treat local storage (internal, SD, USB/external, NVMe if present) first-class with SMB, read-only by default, explicit copy destinations, no delete/move UI.
