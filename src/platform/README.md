# src/platform

Launcher, supervisor, watchdog, MPC stop or suspend, display and
input backends, audio output, and MPC restore.

- Save-work warning before takeover.
- MPC stopped or suspended only by the documented route.
- Clean exit, crash, and hang all restore MPC. No black screen.
- Verify display resolution, framebuffer or DRM/KMS, evdev touch,
  hardware controls where proven, and audio preview route.
- Proven, documented-only, and unknown kept separate.

See [Official SDK](../../docs/OFFICIAL-SDK.md) and
[Architecture](../../docs/ARCHITECTURE.md).

UI framework: LVGL, chosen. Platform work verifies LVGL display and
input backends. No silent framework switch; failure is reported as
unknown or blocked with evidence.

Platform layer reports local drives (internal, SD, USB/external, NVMe if fitted/present), present/absent/read-only/unmounted state, removal events where available, free space, and safe path canonicalisation. Unknown drive routes stay unknown.
