# Third-Party Licences and Compliance Notices

CrateBridge itself is licensed under **GPL-3.0** (see root `LICENSE`).

| Component | Upstream | Pinned Commit | Licence | Integration |
| --- | --- | --- | --- | --- |
| `libsmb2` | `sahlberg/libsmb2` | `f48ceca3184ad718a9db20d98266678adc9dcd80` | LGPL-2.1 | Linked behind `RemoteSource` |
| `netatalk-client` (`libafpsl` / `libafpclient`) | `Netatalk/netatalk-client` | `4fbd66b4bd8424ff52e1928f5297e9d9ae3c6e35` | **GPL-2.0** | **Separate helper binary ONLY** (`cratebridge-afp-helper`); never linked/copied into GPL-3.0 `cratebridge` |
| `libsodium` | `jedisct1/libsodium` (via `robinlinden/libsodium-cmake`) | `9b2848dfc1b917a9410f0de9d81059b26cbfaa8d` | ISC | Linked for encrypted vault |
| `lvgl` | `lvgl/lvgl` | `2d4f6d437706e2033b07379863cac0b8e07068af` | MIT | Linked for UI |
| `rubberband` (4.0.0) | `breakfastquay/rubberband` | `4b373f4502b64ce33aaceb7a6b1fe6283e070715` | **GPL-2.0-or-later** (verified 26 Dec 2026 from `rubberband/RubberBandStretcher.h` & `README.md`) | Compatible with GPL-3.0; default Warp engine (R3) |
| `signalsmith-stretch` | `Signalsmith-Audio/signalsmith-stretch` | `88061fd4eda56a2353c5d65c74aa3f4ccf76f9da` | MIT | Header-only secondary Warp engine |
| `signalsmith-linear` | `Signalsmith-Audio/linear` | `7bb1c8f36794d6980080ce817c91f8da8fe56a66` | MIT | Header-only dependency of Signalsmith Stretch |
| `dr_libs` | `mackron/dr_libs` | `dfbebc36e7a17a0f9511798c1bd77d96f0e74413` | Public Domain / MIT-0 | WAV/FLAC/MP3 decoders |
| `stb` (`stb_vorbis`) | `nothings/stb` | `21866938dc8288aec83f31bb02e655a0d3847cd7` | Public Domain / MIT | OGG Vorbis decoder |
| `nlohmann/json` | `nlohmann/json` | `f19ae72ba9be6d51f0c360915228bfd52077f114` | MIT | IPC & config JSON |
| `cpp-httplib` | `yhirose/cpp-httplib` | `73880a51b32a3312fb2e4515072c6e310f376ded` | MIT | Local companion web page |

Note: Rubber Band Library is explicitly dual-licensed under **GPL-2.0-or-later** (or commercial licence); CrateBridge uses it under GPL terms. SoundTouch, Ableton code, zplane elastique code, and DFOS code are **not** used.
