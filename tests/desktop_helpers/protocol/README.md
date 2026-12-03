`wlr-virtual-pointer-unstable-v1.xml` is the wlroots virtual-pointer protocol,
Copyright © 2019 Josef Gajdusek, under the MIT license reproduced in full in the
XML `<copyright>` element. The fixture is included unmodified from the local
Umbriel checkout's copy of the upstream wlroots protocol:
https://gitlab.freedesktop.org/wlroots/wlr-protocols/-/blob/master/unstable/wlr-virtual-pointer-unstable-v1.xml

The C client is an independent NoTaker test helper. Building it requires only
this fixture, Wayland client development files, and `wayland-scanner`; no sibling
repository is required at build or test runtime.
