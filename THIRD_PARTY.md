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
Their installed distribution packages carry their respective license notices.
