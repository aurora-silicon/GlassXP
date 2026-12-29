# GlassXP Local Graphics Core (`drivers/graphics/core/`)

This directory contains the 47 portable C source, header, module-definition,
include-fragment, and version-resource files integrated locally into GlassXP so
that the entire NT 5 guest build, verification, and packaging pipeline is
standalone with no external `Glass9x` checkout dependency.

## Provenance

- **Upstream origin**: `Glass9x/drivers/graphics/`
- **Recorded base commit**: `2f8d1ff8a6c61d1bbc1f14abe7fe4aa3a1093748`
  (plus local portable graphics-core updates matched by the pre-integration
  audited manifest)
- **Scope**: 47 portable text source, header, `.def`, `.inc`, and `.rc` files
  only. No Win9x binaries, no build outputs, and no Win9x host/tooling scripts
  are included.
- **Maintenance**: Maintained locally within GlassXP under
  `drivers/graphics/core/`. NT 5 adaptations (`gl_nt5.c`, `ddraw_nt5.patch`,
  `ddraw_blit.inc`, `gpu_kernel.c`, `gxp_gpu_client.c`, `drivers/d3d8/`,
  `drivers/d3d9/`) build directly against this local tree.

## Imported File Manifest (47 files)

| Relative Path | Imported SHA-256 |
| --- | --- |
| `compat/compat_wgl.c` | `940c63dce98e823facb8edca0b484baa1b50e03aed962f0e8812abd3d1a76130` |
| `d3d/g9xd3d.c` | `071cb721c76f7c72584e17aac965fc6da98bb94f8f80a609961ff3e4ab5a86bb` |
| `d3d/g9xd3d.def` | `06b4e083c472ad8fa174079062e1936ea518bb858660d01bcd1309e52f8ed193` |
| `d3d/g9xd3d.h` | `b684de3d6aa898230205b9d9c324a62a2c562076b29c847d17d818b5a1fd6d93` |
| `d3d/g9xd3d_lighting.h` | `06807d73fd51df9d5ad2ddf8c6e388f3627c3f2a56bc14fd11c238396d3f0339` |
| `d3d/g9xd3d_pipe.h` | `6c09ca864f06186304f29cd94e3ebec31fd61edc1a39b26891c3bf4dca380b58` |
| `d3d/g9xd3d_stateblock.h` | `5720bb1ad44e5ded8c7c611e257383a4e74cb5cf54a33f1d62c7d647c52e05cf` |
| `ddraw/d3d3_legacy.inc` | `a9df322c8953c2c7f8d87b5e01a8bf259f193c65481d53a4c77edfbb136e61aa` |
| `ddraw/ddraw.c` | `4a9bd6cf9cce3697e87900691ef303725e38f02bc96adbe7021b933f054d2b3f` |
| `ddraw/ddraw.def` | `20562824ab4f6112029ce805d291974bdf9c776cce1eaa42964744809557fd41` |
| `ddraw/ddraw2.h` | `c8f8ec8994875420049d621a415edb602549c20040167a9e69b8143e0e9cc81b` |
| `ddraw/ddraw4.inc` | `8d82f6f395efd0bfb3e3122e8a39df3087d5d4f5cfb99d6f8b4d4822d92f17a0` |
| `ddraw/ddraw_abi.h` | `79431ce31d04649f098e7d71858552e8c6c0441f8308370993d8d74b0b90adb5` |
| `ddraw/ddraw_ver.rc` | `c9d53bd9bd5d6f40496cd8bdd0633d37a745461e65bc32f9fa9dece05a15a356` |
| `ddraw/host_win32_shim.h` | `a2cc3241b61fd168c6469e01240a050cbde369a69f395e86e3dd74a5485ee793` |
| `ddraw/surface_legacy.inc` | `052d558ebbecee8427025eb854ab572968c4227032638fba719e26c88d5a81c0` |
| `ddraw/vidmem.c` | `93d13a26005ce59a7a602d9b7800684315d63e047a019ffa0002d88ec0710e1b` |
| `draw_types.h` | `86dac7959db7cbbb1e29c52e9c5436f0ed83942f29a92bb0d655f2ae94c7719a` |
| `g9xgpu.def` | `9b9ea84af026befbe820c25bd64d408cc37b8cb33d7a8bf76fd9c02544f460f0` |
| `g9xgpu.h` | `da147aafa00d253efdce8114400f0d485c2b585eb9709f28dacc4f31960197dc` |
| `geometry.h` | `16dfe2580645386d438c24fae93ca2c18913b873e86fff2bbf66f0bc59271ae1` |
| `geometry_clip.h` | `da1f4a94f5af7173689deabd702a9f6ee3c39695453a545e55ede4bdb3ddfcce` |
| `geometry_engine.h` | `5fad4ef464ed7ba6e6893ce74d7c727be8a71b657b6b8ec993a39c668fb54aa2` |
| `geometry_light.h` | `40c3f6767f005167d1c9226c0c8c192db13469c2971c3a4c85f3984fa64873af` |
| `gl/arrays.h` | `e11c2bbf9432b15033549612f5bc07088409ba90f93abcd37e9ca27afab81a37` |
| `gl/display_list.h` | `29b86719949ddc02809af7c85448fc52274865df239fd8792ad51683e13c2c03` |
| `gl/evaluators.h` | `6393edf9f13308f43baf0fda8c90f2c9c2a074f84730c6b04370af4c694532dc` |
| `gl/g9xgl.c` | `08bdabba2a28f4789ba683f5341efaa3b9a8b99ae74d9b4da2fc569cf25ebf66` |
| `gl/g9xgl.def` | `8e8a051818a5317ebb82c0eb389d750d12d4bcbd86c5be0a21e3d41f0878a297` |
| `gl/g9xgl.h` | `fae38f1add9e40222e765852d9038ded4818c8c2dab6b5f212b352fd8a0e542b` |
| `gl/game_extras.h` | `b11db1abbadfd7446a4c825a48fbc0bf0c77934ed244cc5984bfbbb6aa77f71a` |
| `gl/lighting.h` | `c8a1df7b0c36b86147774a9f4d0b660814acd3689f1faa2905f008014dd82056` |
| `gl/native_draw.h` | `9a1cced4cfdb244aee975fe925d3f61f309e2786838f6ae761c7ec4f938d812c` |
| `gl/native_light.h` | `7861ad15af87d5c1c09b2340a10e6f40de3b702fcdc2155ed1f67980be224231` |
| `gl/pixel_transfer.h` | `9a8f6a6ba08580e720f5a21f1b6f756c1946438ac734adf1065854f67877be5c` |
| `gl/primitives.h` | `62fe918567af7869b81817cdcf807212eaf92614094eb2fd454ad1dd350ef8b2` |
| `gl/raster_pixels.h` | `839d4db4ab24aa33646e757d86da64a4dda65d0c26d568a69e907903683bba7e` |
| `gl/select_feedback.h` | `d8edfacf6adda13d61b09146c9b936aac03a9699058cd35cc9fc42282a499bb0` |
| `gl/server_state.h` | `d6a356c14a95058e860b2ce9ccee495c4cd01428065bf516f4d2b1ef106ed7e9` |
| `lighting_math.h` | `6504de71834d8f53a9ada9b9eb4ba77ad1d2dca7f46939e6ca46d1fb26b7cb83` |
| `protocol.h` | `6867132448c2b77ce891bc06dd6fc525cc68d1dc33f54c37433e8c15b3f96444` |
| `raster.h` | `90b3e2e9abb30b9f919b9b11bdb151b65ca2bec58808e668aad738cc1428815e` |
| `render.h` | `b7197b8e268365da34411e20799292a8ca0f126e538e6d50ea77b81f191315a3` |
| `rgb565.h` | `c9b06da56fb263e6fe9aa10d7ffdc147ccd8493102e7dcbc74822123bff04d23` |
| `sample_math.h` | `8d71a9ab96bb0a16a5c68fba195e9dc8500d94c3533c17566eeff34b0c544263` |
| `sampling.h` | `4593a553637e58b7992a0bf1cd938bebe48b5816bf77b54c601c83945d11e1b1` |
| `state.h` | `3f98baf985e764cfde9e40086ed0c4ca1401e1479471de05dcc67adf2995dcf8` |
