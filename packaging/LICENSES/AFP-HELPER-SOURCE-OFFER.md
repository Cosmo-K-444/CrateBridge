# GPL-2.0 Source Offer — `cratebridge-afp-helper`

The separate AFP helper executable `cratebridge-afp-helper` uses
`Netatalk/netatalk-client` (`libafpsl` / `libafpclient`), which is licensed
under the **GNU General Public License, Version 2 (GPL-2.0)**.

`cratebridge-afp-helper` is distributed as an **independent executable**
communicating with the GPL-3.0 `cratebridge` binary exclusively over a local
Unix domain socket (length-prefixed JSON control messages + raw binary data
stream). No `Netatalk/netatalk-client` source or object code is linked into
or copied into `cratebridge`.

## Corresponding Source

When distributing binary packages containing `cratebridge-afp-helper`, the
release bundle MUST include:
1. Verbatim `COPYING` (GPL-2.0) from `Netatalk/netatalk-client` commit
   `4fbd66b4bd8424ff52e1928f5297e9d9ae3c6e35`.
2. Complete corresponding source code for `src/afp/helper/` and the exact
   pinned `Netatalk/netatalk-client` commit (plus build scripts), OR a valid
   written offer under GPL-2.0 Section 3(b).
