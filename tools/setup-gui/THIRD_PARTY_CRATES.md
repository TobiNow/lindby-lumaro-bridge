# Rust crates of the setup wizard

Crates compiled into a Linux build of `lumaro-setup` (normal dependencies, target
`x86_64-unknown-linux-gnu`), with the license each crate declares. Where a crate offers a choice
(`A OR B`), any one applies. Regenerate after changing dependencies:

```
cargo tree -e normal --target x86_64-unknown-linux-gnu --prefix none --format "{p}|{l}" | sort -u
```

278 crates.

| Crate | Version | License |
|---|---|---|
| ab_glyph_rasterizer | v0.1.10 | Apache-2.0 |
| ab_glyph | v0.2.33 | Apache-2.0 |
| accesskit_atspi_common | v0.21.2 | MIT OR Apache-2.0 |
| accesskit_consumer | v0.39.3 | MIT OR Apache-2.0 |
| accesskit_unix | v0.24.2 | MIT OR Apache-2.0 |
| accesskit | v0.25.2 | MIT OR Apache-2.0 |
| accesskit_winit | v0.34.3 | Apache-2.0 |
| adler2 | v2.0.1 | 0BSD OR MIT OR Apache-2.0 |
| ahash | v0.8.17 | MIT OR Apache-2.0 |
| allocator-api2 | v0.2.22 | MIT OR Apache-2.0 |
| arboard | v3.7.0 | MIT OR Apache-2.0 |
| arrayref | v0.3.9 | BSD-2-Clause |
| arrayvec | v0.7.9 | MIT OR Apache-2.0 |
| ash | v0.38.0+1.3.281 | MIT OR Apache-2.0 |
| as-raw-xcb-connection | v1.0.1 | MIT OR Apache-2.0 |
| async-broadcast | v0.7.2 | MIT OR Apache-2.0 |
| async-channel | v2.5.0 | Apache-2.0 OR MIT |
| async-executor | v1.14.1 | Apache-2.0 OR MIT |
| async-io | v2.7.0 | Apache-2.0 OR MIT |
| async-lock | v3.5.0 | Apache-2.0 OR MIT |
| async-process | v2.6.0 | Apache-2.0 OR MIT |
| async-recursion | v1.2.0 | MIT OR Apache-2.0 |
| async-signal | v0.2.15 | Apache-2.0 OR MIT |
| async-task | v4.8.0 | Apache-2.0 OR MIT |
| async-trait | v0.1.92 | MIT OR Apache-2.0 |
| atomic-waker | v1.1.2 | Apache-2.0 OR MIT |
| atspi-common | v0.13.0 | Apache-2.0 OR MIT |
| atspi-proxies | v0.13.0 | Apache-2.0 OR MIT |
| atspi | v0.29.0 | Apache-2.0 OR MIT |
| bitflags | v1.3.2 | MIT/Apache-2.0 |
| bitflags | v2.13.2 | MIT OR Apache-2.0 |
| bit-set | v0.10.0 | Apache-2.0 OR MIT |
| bit-vec | v0.9.1 | Apache-2.0 OR MIT |
| blocking | v1.7.0 | Apache-2.0 OR MIT |
| bytemuck_derive | v1.12.1 | Zlib OR Apache-2.0 OR MIT |
| bytemuck | v1.25.2 | Zlib OR Apache-2.0 OR MIT |
| byteorder-lite | v0.1.0 | Unlicense OR MIT |
| calloop | v0.13.0 | MIT |
| calloop | v0.14.5 | MIT |
| calloop-wayland-source | v0.3.0 | MIT |
| calloop-wayland-source | v0.4.2 | MIT |
| cfg-if | v1.0.5 | MIT OR Apache-2.0 |
| codespan-reporting | v0.13.1 | Apache-2.0 |
| color | v0.3.3 | Apache-2.0 OR MIT |
| concurrent-queue | v2.5.0 | Apache-2.0 OR MIT |
| crc32fast | v1.5.6 | MIT OR Apache-2.0 |
| crossbeam-utils | v0.8.23 | MIT OR Apache-2.0 |
| cursor-icon | v1.2.0 | MIT OR Apache-2.0 OR Zlib |
| displaydoc | v0.2.7 | MIT OR Apache-2.0 |
| dlib | v0.5.3 | MIT |
| document-features | v0.2.12 | MIT OR Apache-2.0 |
| downcast-rs | v1.2.1 | MIT/Apache-2.0 |
| dpi | v0.1.2 | Apache-2.0 AND MIT |
| ecolor | v0.38.1 | MIT OR Apache-2.0 |
| eframe | v0.38.1 | MIT OR Apache-2.0 |
| egui_system_font_provider | v0.38.1 | MIT OR Apache-2.0 |
| egui | v0.38.1 | MIT OR Apache-2.0 |
| egui-wgpu | v0.38.1 | MIT OR Apache-2.0 |
| egui-winit | v0.38.1 | MIT OR Apache-2.0 |
| either | v1.19.0 | MIT OR Apache-2.0 |
| emath | v0.38.1 | MIT OR Apache-2.0 |
| endi | v1.1.1 | MIT |
| enumflags2_derive | v0.7.12 | MIT OR Apache-2.0 |
| enumflags2 | v0.7.12 | MIT OR Apache-2.0 |
| epaint_default_fonts | v0.38.1 | (MIT OR Apache-2.0) AND OFL-1.1 AND Ubuntu-font-1.0 |
| epaint | v0.38.1 | MIT OR Apache-2.0 |
| equivalent | v1.0.3 | Apache-2.0 OR MIT |
| errno | v0.3.15 | MIT OR Apache-2.0 |
| euclid | v0.22.14 | MIT OR Apache-2.0 |
| event-listener-strategy | v0.5.4 | Apache-2.0 OR MIT |
| event-listener | v5.4.2 | Apache-2.0 OR MIT |
| fastrand | v2.5.0 | Apache-2.0 OR MIT |
| fdeflate | v0.3.7 | MIT OR Apache-2.0 |
| fearless_simd_macros | v0.1.0 | Apache-2.0 OR MIT |
| fearless_simd | v1.3.0 | Apache-2.0 OR MIT |
| fixedbitset | v0.5.9 | MIT OR Apache-2.0 |
| flate2 | v1.1.11 | MIT OR Apache-2.0 |
| foldhash | v0.1.5 | Zlib |
| foldhash | v0.2.0 | Zlib |
| fontique | v0.13.0 | Apache-2.0 OR MIT |
| font-types | v0.12.7 | MIT OR Apache-2.0 |
| form_urlencoded | v1.2.3 | MIT OR Apache-2.0 |
| futures-core | v0.3.34 | MIT OR Apache-2.0 |
| futures-io | v0.3.34 | MIT OR Apache-2.0 |
| futures-lite | v2.7.0 | Apache-2.0 OR MIT |
| futures-macro | v0.3.34 | MIT OR Apache-2.0 |
| futures-task | v0.3.34 | MIT OR Apache-2.0 |
| futures-util | v0.3.34 | MIT OR Apache-2.0 |
| gethostname | v1.1.0 | Apache-2.0 |
| getrandom | v0.4.4 | MIT OR Apache-2.0 |
| glifo | v0.5.0 | Apache-2.0 OR MIT |
| glow | v0.17.0 | MIT OR Apache-2.0 OR Zlib |
| gpu-allocator | v0.28.0 | MIT OR Apache-2.0 |
| guillotiere | v0.7.0 | MIT/Apache-2.0 |
| half | v2.7.1 | MIT OR Apache-2.0 |
| harfrust | v0.15.0 | MIT |
| hashbrown | v0.15.5 | MIT OR Apache-2.0 |
| hashbrown | v0.16.1 | MIT OR Apache-2.0 |
| hashbrown | v0.17.2 | MIT OR Apache-2.0 |
| hex | v0.4.3 | MIT OR Apache-2.0 |
| icu_collections | v2.4.0 | Unicode-3.0 |
| icu_locale_core | v2.4.0 | Unicode-3.0 |
| icu_normalizer_data | v2.4.0 | Unicode-3.0 |
| icu_normalizer | v2.4.0 | Unicode-3.0 |
| icu_properties_data | v2.4.0 | Unicode-3.0 |
| icu_properties | v2.4.0 | Unicode-3.0 |
| icu_provider | v2.4.0 | Unicode-3.0 |
| idna_adapter | v1.2.2 | Apache-2.0 OR MIT |
| idna | v1.1.0 | MIT OR Apache-2.0 |
| image | v0.25.10 | MIT OR Apache-2.0 |
| indexmap | v2.15.0 | Apache-2.0 OR MIT |
| itertools | v0.15.0 | MIT OR Apache-2.0 |
| khronos-egl | v6.0.0 | MIT/Apache-2.0 |
| kurbo | v0.13.2 | Apache-2.0 OR MIT |
| libc | v0.2.191 | MIT OR Apache-2.0 |
| libloading | v0.8.9 | ISC |
| libm | v0.2.16 | MIT |
| linebender_resource_handle | v0.1.1 | Apache-2.0 OR MIT |
| linux-raw-sys | v0.12.1 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT |
| linux-raw-sys | v0.4.15 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT |
| litemap | v0.8.3 | Unicode-3.0 |
| litrs | v1.1.0 | MIT OR Apache-2.0 |
| lock_api | v0.4.14 | MIT OR Apache-2.0 |
| log | v0.4.35 | MIT OR Apache-2.0 |
| memchr | v2.8.4 | Unlicense OR MIT |
| memmap2 | v0.9.12 | MIT OR Apache-2.0 |
| miniz_oxide | v0.8.9 | MIT OR Zlib OR Apache-2.0 |
| miniz_oxide | v0.9.1 | MIT OR Zlib OR Apache-2.0 |
| moxcms | v0.8.2 | BSD-3-Clause OR Apache-2.0 |
| naga-types | v30.0.2 | MIT OR Apache-2.0 |
| naga | v30.0.2 | MIT OR Apache-2.0 |
| nix | v0.26.4 | MIT |
| nohash-hasher | v0.2.0 | Apache-2.0 OR MIT |
| nom | v8.0.0 | MIT |
| num-traits | v0.2.19 | MIT OR Apache-2.0 |
| once_cell | v1.21.4 | MIT OR Apache-2.0 |
| ordered-float | v5.5.1 | MIT |
| ordered-stream | v0.2.0 | MIT OR Apache-2.0 |
| os_pipe | v1.2.4 | MIT |
| owned_ttf_parser | v0.25.3 | Apache-2.0 |
| parking_lot_core | v0.9.12 | MIT OR Apache-2.0 |
| parking_lot | v0.12.5 | MIT OR Apache-2.0 |
| parking | v2.2.1 | Apache-2.0 OR MIT |
| parlance | v0.1.2 | Apache-2.0 OR MIT |
| peniko | v0.6.1 | Apache-2.0 OR MIT |
| percent-encoding | v2.3.2 | MIT OR Apache-2.0 |
| petgraph | v0.8.3 | MIT OR Apache-2.0 |
| phf_generator | v0.14.0 | MIT |
| phf_macros | v0.14.0 | MIT |
| phf_shared | v0.14.0 | MIT |
| phf | v0.14.0 | MIT |
| pin-project-lite | v0.2.19 | Apache-2.0 OR MIT |
| piper | v0.2.5 | MIT OR Apache-2.0 |
| png | v0.18.1 | MIT OR Apache-2.0 |
| polling | v3.12.0 | Apache-2.0 OR MIT |
| poll-promise | v0.3.0 | MIT OR Apache-2.0 |
| pollster | v1.0.3 | MIT OR Apache-2.0 |
| polycool | v0.4.0 | MIT OR Apache-2.0 |
| potential_utf | v0.1.6 | Unicode-3.0 |
| presser | v0.3.1 | MIT OR Apache-2.0 |
| proc-macro2 | v1.0.107 | MIT OR Apache-2.0 |
| proc-macro-crate | v3.5.0 | MIT OR Apache-2.0 |
| profiling | v1.0.18 | MIT OR Apache-2.0 |
| pxfm | v0.2.2 | BSD-3-Clause OR Apache-2.0 |
| quick-xml | v0.41.0 | MIT |
| quote | v1.0.47 | MIT OR Apache-2.0 |
| raw-window-handle | v0.6.2 | MIT OR Apache-2.0 OR Zlib |
| read-fonts | v0.46.0 | MIT OR Apache-2.0 |
| renderdoc-sys | v1.1.0 | MIT OR Apache-2.0 |
| rustc-hash | v1.1.0 | Apache-2.0/MIT |
| rustc-hash | v2.1.5 | Apache-2.0 OR MIT |
| rustix | v0.38.44 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT |
| rustix | v1.1.6 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT |
| scoped-tls | v1.0.1 | MIT/Apache-2.0 |
| scopeguard | v1.2.0 | MIT OR Apache-2.0 |
| sctk-adwaita | v0.10.1 | MIT |
| self_cell | v1.3.0 | Apache-2.0 OR GPL-2.0-only |
| serde_core | v1.0.230 | MIT OR Apache-2.0 |
| serde_derive | v1.0.230 | MIT OR Apache-2.0 |
| serde_repr | v0.1.21 | MIT OR Apache-2.0 |
| serde | v1.0.230 | MIT OR Apache-2.0 |
| serialport | v4.10.1 | MPL-2.0 |
| signal-hook-registry | v1.4.9 | MIT OR Apache-2.0 |
| simd-adler32 | v0.3.10 | MIT |
| siphasher | v1.0.5 | MIT OR Apache-2.0 |
| skrifa | v0.49.0 | MIT OR Apache-2.0 |
| slab | v0.4.12 | MIT |
| smallvec | v1.16.7 | MIT OR Apache-2.0 |
| smithay-client-toolkit | v0.19.2 | MIT |
| smithay-client-toolkit | v0.20.0 | MIT |
| smithay-clipboard | v0.7.3 | MIT |
| smol_str | v0.2.2 | MIT OR Apache-2.0 |
| spirv | v0.4.0+sdk-1.4.341.0 | Apache-2.0 |
| stable_deref_trait | v1.2.1 | MIT OR Apache-2.0 |
| static_assertions | v1.1.0 | MIT OR Apache-2.0 |
| strict-num | v0.1.1 | MIT |
| synstructure | v0.14.0 | MIT |
| syn | v2.0.119 | MIT OR Apache-2.0 |
| syn | v3.0.10 | MIT OR Apache-2.0 |
| sys-locale | v0.3.2 | MIT OR Apache-2.0 |
| thiserror-impl | v1.0.69 | MIT OR Apache-2.0 |
| thiserror-impl | v2.0.21 | MIT OR Apache-2.0 |
| thiserror | v1.0.69 | MIT OR Apache-2.0 |
| thiserror | v2.0.21 | MIT OR Apache-2.0 |
| tiny-skia-path | v0.11.4 | BSD-3-Clause |
| tiny-skia | v0.11.4 | BSD-3-Clause |
| tinystr | v0.8.5 | Unicode-3.0 |
| toml_datetime | v1.1.3+spec-1.1.0 | MIT OR Apache-2.0 |
| toml_edit | v0.25.22+spec-1.1.0 | MIT OR Apache-2.0 |
| toml_parser | v1.1.7+spec-1.1.0 | MIT OR Apache-2.0 |
| tracing-attributes | v0.1.32 | MIT |
| tracing-core | v0.1.37 | MIT |
| tracing | v0.1.45 | MIT |
| tree_magic_mini | v3.2.2 | MIT |
| ttf-parser | v0.25.1 | MIT OR Apache-2.0 |
| type-map | v0.5.1 | MIT/Apache-2.0 |
| unescaper | v0.1.10 | MIT OR GPL-3.0-only |
| unicode-general-category | v1.1.0 | Apache-2.0 |
| unicode-ident | v1.0.27 | (MIT OR Apache-2.0) AND Unicode-3.0 |
| unicode-properties | v0.1.5 | (MIT OR Apache-2.0) AND Unicode-3.0 |
| unicode-script | v0.5.9 | MIT OR Apache-2.0 |
| unicode-segmentation | v1.14.0 | MIT OR Apache-2.0 |
| unicode-width | v0.2.3 | MIT OR Apache-2.0 |
| url | v2.5.9 | MIT OR Apache-2.0 |
| utf8_iter | v1.1.0 | Apache-2.0 OR MIT |
| utf_types | v1.0.0 | Apache-2.0 OR MIT |
| uuid | v1.29.3 | Apache-2.0 OR MIT |
| vello_common | v0.4.0 | Apache-2.0 OR MIT |
| vello_cpu | v0.4.0 | Apache-2.0 OR MIT |
| wayland-backend | v0.3.17 | MIT |
| wayland-client | v0.31.15 | MIT |
| wayland-csd-frame | v0.3.0 | MIT |
| wayland-cursor | v0.31.14 | MIT |
| wayland-protocols-experimental | v20250721.0.1 | MIT |
| wayland-protocols-misc | v0.3.12 | MIT |
| wayland-protocols-plasma | v0.3.12 | MIT |
| wayland-protocols | v0.32.13 | MIT |
| wayland-protocols-wlr | v0.3.12 | MIT |
| wayland-scanner | v0.31.11 | MIT |
| wayland-sys | v0.31.11 | MIT |
| webbrowser | v1.2.8 | MIT OR Apache-2.0 |
| web-time | v1.1.0 | MIT OR Apache-2.0 |
| wgpu-core-deps-windows-linux-android | v30.0.2 | MIT OR Apache-2.0 |
| wgpu-core | v30.0.2 | MIT OR Apache-2.0 |
| wgpu-hal | v30.0.2 | MIT OR Apache-2.0 |
| wgpu-naga-bridge | v30.0.2 | MIT OR Apache-2.0 |
| wgpu-types | v30.0.2 | MIT OR Apache-2.0 |
| wgpu | v30.0.2 | MIT OR Apache-2.0 |
| winit | v0.30.13 | Apache-2.0 |
| winnow | v1.0.5 | MIT |
| wl-clipboard-rs | v0.9.5 | MIT OR Apache-2.0 |
| writeable | v0.6.4 | Unicode-3.0 |
| x11-dl | v2.21.0 | MIT |
| x11rb-protocol | v0.13.2 | MIT OR Apache-2.0 |
| x11rb | v0.13.2 | MIT OR Apache-2.0 |
| xcursor | v0.3.12 | MIT |
| xkbcommon-dl | v0.4.2 | MIT |
| xkeysym | v0.2.1 | MIT OR Apache-2.0 OR Zlib |
| yeslogic-fontconfig-sys | v6.0.2 | MIT |
| yoke-derive | v0.8.4 | Unicode-3.0 |
| yoke | v0.8.4 | Unicode-3.0 |
| zbus-lockstep-macros | v0.5.2 | MIT |
| zbus-lockstep | v0.5.2 | MIT |
| zbus_macros | v5.19.0 | MIT |
| zbus_names | v4.3.5 | MIT |
| zbus | v5.19.0 | MIT |
| zbus_xml | v5.2.1 | MIT |
| zcheapstr | v1.4.0 | MIT |
| zerocopy-derive | v0.8.66 | BSD-2-Clause OR Apache-2.0 OR MIT |
| zerocopy | v0.8.66 | BSD-2-Clause OR Apache-2.0 OR MIT |
| zerofrom-derive | v0.1.8 | Unicode-3.0 |
| zerofrom | v0.1.8 | Unicode-3.0 |
| zerotrie | v0.2.5 | Unicode-3.0 |
| zerovec-derive | v0.11.7 | Unicode-3.0 |
| zerovec | v0.11.9 | Unicode-3.0 |
| zvariant_derive | v5.15.1 | MIT |
| zvariant_utils | v4.2.0 | MIT |
| zvariant | v5.15.1 | MIT |
