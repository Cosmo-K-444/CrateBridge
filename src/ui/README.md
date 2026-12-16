# src/ui

Full-screen takeover UI for the MPC touchscreen.

- LVGL first choice. Dear ImGui plus SDL fallback only if LVGL
  licence, aarch64 static packaging, display backend, or input
  backend fails verification.
- Touch first. Pads, buttons, and encoder only where proven.
- Web UI optional debug or admin only, if trivial. Not main UI.
- No plugin touchscreen UI.

See [Architecture](../../docs/ARCHITECTURE.md),
[UX](../../docs/UX.md), and [Decisions](../../docs/DECISIONS.md) D6.
