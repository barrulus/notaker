# Third party components

## Rummage and Nordend

The native platform layer under `vendor/rummage` is adapted from
[Rummage](https://github.com/barrulus/rummage), a fork of
[Nordend](https://github.com/pankaspe/nordend-fm).

Copyright (c) 2026 pankaspe. Licensed under the MIT license, reproduced in
`vendor/rummage/LICENSE`. `vendor/rummage/SOURCE.json` records the source revision,
selected source paths and original file hashes. See `vendor/rummage/README.md`
for the reuse boundary and local changes.

System libraries are linked separately, not copied into this repository. The
platform uses Wayland, EGL/OpenGL ES, xkbcommon, FreeType, HarfBuzz, FriBidi, Fontconfig and sdbus-c++.
Markdown parsing uses MD4C; its md4c-html companion supplies entity decoding only.
No HTML is executed or rendered by a browser. Unicode operations use utf8proc.
Their installed distribution packages carry their respective license notices.

## Desktop test protocol

`tests/desktop_helpers/protocol/wlr-virtual-pointer-unstable-v1.xml` is an
MIT-licensed wlr-protocols fixture used only by the independent input test client.
Its original notices are retained; see the adjacent README for source attribution.
Generated protocol bindings are build products, not vendored application code.
