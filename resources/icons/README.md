# Application icons

Application artwork is now loaded from real SVG paths and shapes, including the
file browser, terminal menus, connection actions and Docker service catalog.
The original colors and subjects are retained. The 128 PNG originals superseded
by SVG were removed on 2026-12-07 after checking code, QRC and packaging
references. Only the retained application logos below still use raster formats.

`logo.png`, `logo.ico`, `logo.icns`, `cubeShell.png` and `docs-log.png` are the
deliberately retained application logos. Documentation screenshots and QR codes
under `docs/images` are outside this application-icon migration.

## Artwork and provenance

- The 21 pre-existing `icons8-*.svg` files are unchanged. Their original provenance
  and licensing remain unchanged; the filename alone is not a license grant.
  User-supplied replacements made during this migration are also preserved
  unchanged and identified individually in `svg-sources.json`.
- New general-purpose icons and file labels are vector redraws of the existing
  artwork. Labels are stored as paths, with no runtime font dependency.
- Language and service marks use **Devicon v2.17.0** (MIT;
  `LICENSE-Devicon.txt`) and **Simple Icons 15.0.0** (CC0;
  `LICENSE-SimpleIcons.txt`). Colors are adjusted only where needed to match the
  previous PNG. Logo artwork continues to identify its respective product.
- Kubernetes, Hermes and Nginx reuse the existing `brands/` resources; their
  upstream notices and source details are in `brands/README.md`.
- Seata, Kingbase and OceanBase use simplified vector reconstructions of the
  existing artwork, with outlined lettering for clearer small-size rendering.
  The alternate `zookeeper1_128.svg` preserves the existing PNG contours using
  VTracer 0.6.12. These are actual vector paths, without embedded PNG data.
  The original artwork rights
  remain unchanged; no new third-party license is asserted for these conversions.

`svg-sources.json` records the source and adjustments for every root-level SVG.
PNG filenames in provenance entries identify the former source artwork; they
are historical references, not files required at build time or runtime.
Fetched upstream files are pinned to release tags and require no runtime network
access. New files were created on 2026-12-07.

## Qt integration and validation

`icons.qrc` exposes each SVG at `:/<filename>.svg`. In particular, Docker service
lookups use `:/<service>_128.svg`; file-type recognition still matches the original
file extensions. Qt's SVG icon engine renders at the requested size and screen
pixel ratio. Linux packaging includes `iconengines`, while the existing macOS,
Windows and HarmonyOS deployment paths provide the Qt SVG plugins.

```sh
cmake --build build-macos-local --target cube-shell svg_icon_resources_test -j 6
ctest --test-dir build-macos-local -R '^svg_icon_resources_test$' --output-on-failure
```

The test reads embedded QRC assets, rejects embedded raster images/external
references, renders every SVG at 16/24/48 px and 1×/2×/3× DPR, checks normal,
disabled and selected states, and exercises file-type and standard service icon
selection. Visual review covers both light and dark backgrounds.
