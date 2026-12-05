# Legion Control Center — Asset Provenance (`resources/PROVENANCE.md`)

> **Purpose:** Auditable provenance manifest for all bundled fonts, SVG icon assets, and upstream licenses embedded in `legion-ui.exe` via `resources/resources.qrc`.  
> **Policy:** No unpinned `latest` downloads. Upstream SVG and font binaries are stored unmodified; runtime stroke color and stroke width (`1.5`) adjustments are performed in memory by `LccSvgIconProvider`.

---

## 1. Upstream Release Sources

| Asset Family | Exact Version | Release / Tag | License | License File in Repo | Download URL | Upstream Archive SHA-256 |
|---|---|---|---|---|---|---|
| **Inter** | `4.1` | `v4.1` (`2024-11-16`) | SIL Open Font License 1.1 (`OFL-1.1`) | `resources/fonts/INTER_LICENSE.txt` | `https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip` | `9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e` |
| **JetBrains Mono** | `2.304` | `v2.304` (`2023-01-14`) | SIL Open Font License 1.1 (`OFL-1.1`) | `resources/fonts/JETBRAINS_MONO_OFL.txt` | `https://github.com/JetBrains/JetBrainsMono/releases/download/v2.304/JetBrainsMono-2.304.zip` | `6f6376c6ed2960ea8a963cd7387ec9d76e3f629125bc33d1fdcd7eb7012f7bbf` |
| **Lucide Icons** | `1.87.0` | `1.87.0` (`2026-12-03`) | ISC License (`ISC`) | `resources/icons/lucide/LICENSE` | `https://github.com/lucide-icons/lucide/archive/refs/tags/1.87.0.zip` | `ac273403e5140e3969390d574e117a09cc145960d31dbe8840f6c02727e7a818` |

---

## 2. Bundled Fonts & License Files (`resources/fonts/`)

| File Path | Upstream Archive Entry | Size (Bytes) | License | SHA-256 |
|---|---|---:|---|---|
| `resources/fonts/INTER_LICENSE.txt` | `LICENSE.txt` (`Inter-4.1.zip`) | 4380 | SIL OFL 1.1 | `262481e844521b326f5ecd053e59b98c8b2da78c8ee1bdbb6e8174305e54935a` |
| `resources/fonts/Inter-Regular.ttf` | `extras/ttf/Inter-Regular.ttf` | 411640 | SIL OFL 1.1 | `40d692fce188e4471e2b3cba937be967878f631ad3ebbbdcd587687c7ebe0c82` |
| `resources/fonts/Inter-Medium.ttf` | `extras/ttf/Inter-Medium.ttf` | 417300 | SIL OFL 1.1 | `97ad806f526e41546d46365bb3a393145f75b7b1568913db74549ad8b8dba872` |
| `resources/fonts/Inter-SemiBold.ttf` | `extras/ttf/Inter-SemiBold.ttf` | 419744 | SIL OFL 1.1 | `78a843fade9d4612a5567302fb595b56976eb5fcebf4fea5a5912d638bafcde3` |
| `resources/fonts/JETBRAINS_MONO_OFL.txt` | `OFL.txt` (`JetBrainsMono-2.304.zip`) | 4399 | SIL OFL 1.1 | `30f0c136e3c88e422d0791acd97238870f9054a9729bc34cf2ff0d4ed8cac4ad` |
| `resources/fonts/JetBrainsMono-Regular.ttf` | `fonts/ttf/JetBrainsMono-Regular.ttf` | 273900 | SIL OFL 1.1 | `a0bf60ef0f83c5ed4d7a75d45838548b1f6873372dfac88f71804491898d138f` |
| `resources/fonts/JetBrainsMono-Medium.ttf` | `fonts/ttf/JetBrainsMono-Medium.ttf` | 273860 | SIL OFL 1.1 | `31c92d01a8a08528b718a43addf0ad3df0af2ca4b7b3290a452f70f358e14d3d` |
| `resources/fonts/JetBrainsMono-SemiBold.ttf` | `fonts/ttf/JetBrainsMono-SemiBold.ttf` | 277092 | SIL OFL 1.1 | `1b3bfa1ed5665a4ce3f9feb68d2d4e40e70bf8b4b7d9a3edd418f321b4e166a0` |

> **Note on `JetBrainsMono-SemiBold.ttf`:** Included in addition to Regular (`400`) and Medium (`500`) so `Theme.typeKpiHero` (`24px`, weight `600`, `DESIGN_SYSTEM.md` §3) renders with native SemiBold glyphs rather than synthetic DirectWrite bolding.

---

## 3. Curated Lucide Icons 1.87.0 (`resources/icons/lucide/`, 42 SVGs + License)

All entries below were extracted verbatim from `lucide-1.87.0/icons/<name>.svg` and `lucide-1.87.0/LICENSE` inside `lucide-1.87.0.zip`.

| File Path | Size (Bytes) | License | SHA-256 |
|---|---:|---|---|
| `resources/icons/lucide/LICENSE` | 3208 | ISC | `b495047bd93a9b06913511076f504daba17d5bbeb3e0650f3bb53a4220329c57` |
| `resources/icons/lucide/activity.svg` | 346 | ISC | `050fbcda05e13c2051cf857683645e19c6b180861ef4d0cc28a6f09ba1ea1666` |
| `resources/icons/lucide/check.svg` | 239 | ISC | `7f33acc9a77a61659531044525fc008edebe215bf4dcf1c789c8674ad3277db0` |
| `resources/icons/lucide/chevron-down.svg` | 236 | ISC | `66ea878e72ed3488bb3b464c39dfdccee8d1f78e560dccea40e5e12da0e87e87` |
| `resources/icons/lucide/chevron-left.svg` | 238 | ISC | `83b0681aa38bf55e9d52a1e4b4cced624abe1fe7678ecafda133a574f1161d93` |
| `resources/icons/lucide/chevron-right.svg` | 237 | ISC | `2758143d7b2434e4aa7307dfd34405c87909ff4052f21b5f3f40d45224b4f19b` |
| `resources/icons/lucide/chevron-up.svg` | 238 | ISC | `d09f13fcbef3c493ead7e4663b5ee91804fec38d5edb5e7cc3acfbd547641cf4` |
| `resources/icons/lucide/circle-check.svg` | 278 | ISC | `9711e045a5999f8a3b0782eb88e09b04e0559bc7b379dcc0a4ae645223e10345` |
| `resources/icons/lucide/circle-exclamation-point.svg` | 332 | ISC | `ce3e98b7a03b78c0071131df42466e4e1ff5187fccad30e739ec9ce951cf685a` |
| `resources/icons/lucide/command.svg` | 295 | ISC | `403972f508e49217baa1371f52d856a25c67eca1d324557c0455b1a657d109fc` |
| `resources/icons/lucide/cpu.svg` | 590 | ISC | `ec83bb69ec029d367d749afc445b39c8e95891ebf99b0400652677c2b149b99c` |
| `resources/icons/lucide/download.svg` | 318 | ISC | `3daeee13ded5a3afa2198b1bb4e2262d163922f97d96ac6ff9953e8ed4fe039d` |
| `resources/icons/lucide/external-link.svg` | 332 | ISC | `3891241b8c3bfc3a8a930078f26ffc5a7e9763da6d0162ace2050b28d4c1d1fe` |
| `resources/icons/lucide/fan.svg` | 420 | ISC | `e2ae12331e390700d40589712a992d364648a2300c8c013da588ed9636f98ccf` |
| `resources/icons/lucide/folder-open.svg` | 401 | ISC | `ee57452b40e71df310214091dd9da1941a397c83197b8ff8d7ae66dd4242578b` |
| `resources/icons/lucide/funnel.svg` | 370 | ISC | `288f869330602e29a640099ffc5d6ac01caadad2ef6f8aac1138b8bf91ccd752` |
| `resources/icons/lucide/gamepad-2.svg` | 655 | ISC | `99cf9d41689d0bb12dc7e2eed41716d26399c7486a8a80ba70b0d38406741598` |
| `resources/icons/lucide/hard-drive.svg` | 459 | ISC | `324363c40f54e4ca843de0ad1d023b063b70a26a83bb2e0a9e9f4aad9af37378` |
| `resources/icons/lucide/inbox.svg` | 387 | ISC | `6f13ba2ff2ce58d4c3751c8a6fa98bce8d85267b494485e2e7a1227ae6c9dc87` |
| `resources/icons/lucide/info.svg` | 294 | ISC | `bc977a64eb96f3e9c1041ffd09a3fceb70e3e65c02b571f76064062ed31f3cb9` |
| `resources/icons/lucide/layout-dashboard.svg` | 416 | ISC | `281ab865b4c04dab32a04023473e448f58be6a7ad90769450ac3349d79dc4aed` |
| `resources/icons/lucide/loader-circle.svg` | 251 | ISC | `043021bb903919668804bdb6fee0342072e4ffea5f03fbd857774c440179ad3b` |
| `resources/icons/lucide/lock.svg` | 309 | ISC | `d2cfe60cac8deaef36442b5c8218c1e61abe18222784b2a370ea090d13fca840` |
| `resources/icons/lucide/memory-stick.svg` | 510 | ISC | `9214439ac142c10156434542908436087fb174c71c46e30cfb46971c56ba33d2` |
| `resources/icons/lucide/panel-left.svg` | 284 | ISC | `029f67b9e3eeb7ddf7c7c499b174c50388725e8ea50d4ea59ed7dbaf8d61cb82` |
| `resources/icons/lucide/play.svg` | 306 | ISC | `d7c34786135922a92b6896f6c2384ceeb0346afbf6041dc79982011411409833` |
| `resources/icons/lucide/plus.svg` | 256 | ISC | `7f6af73bf1ff6c4bca3f18351c8d1bdec6749c0c2530c4de5da85d520c21df17` |
| `resources/icons/lucide/refresh-cw.svg` | 392 | ISC | `2e10dd403c85a24f163d59fc6151aa21147fe9402e1305dfc8979208caee8944` |
| `resources/icons/lucide/rotate-ccw.svg` | 297 | ISC | `622685386ab4017eabfde01cd74550a20b1924df233b353f73b6b155371f2afd` |
| `resources/icons/lucide/scroll-text.svg` | 419 | ISC | `57739b59816cedf5b2fd92559784431ce59f3d14eb77eabb659591b6789e223d` |
| `resources/icons/lucide/search.svg` | 275 | ISC | `283d371c2e433817bb9c0c8310caa6c77fa4177c0f4f1168d9c83b97af7389dc` |
| `resources/icons/lucide/settings.svg` | 586 | ISC | `0ae27fd0f81999229e3127ac96c5b32edfea448e291d509e76212b917551d66b` |
| `resources/icons/lucide/shield-check.svg` | 415 | ISC | `8d4fcdbde5bba4abb1a2f6fe53e37ceb6343a1d5449a9d88f6f97c1971d26c4e` |
| `resources/icons/lucide/shield-exclamation-point.svg` | 435 | ISC | `803008bc82bc53984204730f0bfc1ef5b20c8a7c588b9779948c691e03158c5c` |
| `resources/icons/lucide/sliders-horizontal.svg` | 422 | ISC | `e43a00e5eb684e6cbb61083bed2528d7a3fa5f265693eb2b5f314cd432aa65f4` |
| `resources/icons/lucide/square.svg` | 261 | ISC | `bd979354f0ab184b95cecf03eedefe40c2dc65830ac6d7e60017b2b25a354acb` |
| `resources/icons/lucide/terminal.svg` | 261 | ISC | `4f9b6488b237757d5cb615ccd07502fa99774826839e2a99017784bdb2596f1a` |
| `resources/icons/lucide/thermometer.svg` | 265 | ISC | `3f21cd08d563fdeb5523c7bff3b38cf0b3eadb67e55e0cdf2bdd8f458b1c403b` |
| `resources/icons/lucide/trash.svg` | 389 | ISC | `27299f69ad7c6272be64b1b8e2d48cbd6dcf0ef0d4f92827a1affa945c91700e` |
| `resources/icons/lucide/triangle-exclamation-point.svg` | 345 | ISC | `4866f38b8560d410f21e3226413e0b77997b6dfbb6931fadfe0a0d5aef9ffeb4` |
| `resources/icons/lucide/workflow.svg` | 351 | ISC | `ae99ea8f56a2835a2cca35b2fbb57643ab73443610970dba23e24bd9df75cfec` |
| `resources/icons/lucide/x.svg` | 260 | ISC | `4a9cdab38fbb96162e7dace28e33f4ca0e49d8963a6162abc3d4691b7d675117` |
| `resources/icons/lucide/zap.svg` | 400 | ISC | `49f6813cc6f15731294eff8122a294659b9a67c664c78cdfdc88d4a975d43161` |
