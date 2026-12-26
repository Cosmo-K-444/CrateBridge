# src/afp

Placeholder. See [Decisions](../../docs/DECISIONS.md#d8-afp-included--pinned-upstream-and-ipc), [Architecture](../../docs/ARCHITECTURE.md), and [Gemini tasks](../../docs/GEMINI-TASKS.md).

Pinned AFP helper design (26 Dec 2026):

- Upstream: **`Netatalk/netatalk-client`** (GPL-2.0).
- Separate helper process calling the **`libafpsl` / `libafpclient`**
  C API directly. Do not link or copy Netatalk Client code into the
  GPL-3.0 CrateBridge binary.
- IPC: **Unix domain socket** with length-prefixed JSON control
  messages and raw binary data streaming for reads/writes.
- Sits behind `RemoteSource` with Load and Save (with overwrite; no
  rename or move) and Copy/Import flows.
- Package ships GPL-2.0 licence notices and corresponding source/offer
  for the helper.
- Core build sources are Local storage, SMB2/3 (`libsmb2`), and AFP
  helper; cloud OAuth sources are deferred. See
  [Decisions](../../docs/DECISIONS.md).
