# Rummage platform subset

This directory contains a selected subset of Rummage's native Linux/Wayland UI,
originally forked from Nordend. See LICENSE for the retained MIT license and
SOURCE.json for the exact source revision, per-file source paths and original
SHA-256 hashes. The hashes describe imported content before NoTaker changes.

The subset provides windowing, an event loop, EGL/GLES drawing, FreeType/HarfBuzz
font shaping, pointer/keyboard/input-method handling, asynchronous MIME clipboard
and drag-and-drop transport, basic text fields, scrolling, activation and an
offscreen renderer. Namespace names remain `rummage` to make upstream comparison
straightforward. It does not include the file-manager application, SVG/icon theme
loader, codecs, filesystem browser or a GTK/Qt dependency.

NoTaker supplies its own application, document editor, note storage and image
import policy. The `AccessibleFrame` types retain semantic drawing hooks; an
included native AT-SPI bridge must be connected by the application for assistive
technology access. The bridge uses sdbus-c++ and is relabelled as NoTaker.

Build through `src/platform/CMakeLists.txt` or add this directory directly.
The `notaker-platform-smoke` executable renders a PPM image with `--snapshot PATH`
or opens two distinct `notaker` / `notaker-scratch` surfaces with `--wayland`.
The latter returns success after both surfaces have presented a frame. A protocol
trace (`WAYLAND_DEBUG=client`) can confirm app IDs are set before initial mapping.

NoTaker changes: FontSystem now resolves bidirectional levels with FriBidi, splits
font/script/direction runs, and shapes each with an explicit HarfBuzz direction.
ShapedGlyph exposes the run direction while preserving logical byte clusters.
Source tabs render at four-column tab stops while retaining their original bytes.
The original single-line TextField is retained for small inputs; it is not the
document editor and its cursor model remains code-point based.

NoTaker also binds the stable Wayland presentation-time protocol. Setting
`NOTAKER_TRACE_PRESENTATION` to a writable JSONL path enables input-delivery and
compositor-presentation timestamps, plus application discovery/search events, for
the performance harness. Normal runs request no measurement feedback and write no
trace. These timestamps describe compositor presentation, not physical input or
display latency. Ordinary frame callbacks remain pacing signals.

The AT-SPI bridge forwards keyboard events to assistive-technology listeners
before ordinary application handling, with ordered asynchronous replies and bounded
timeouts. IME edits remain ordered with keys; focus changes invalidate stale input.
Text-change events report the changed Unicode range instead of replacing the whole
accessible document on every edit.

Rounded boxes optionally support a vertical fill gradient in the existing
instanced batch. NoTaker uses it for glass controls; solid fills, shadows and
sectors retain their previous rendering and premultiplied-alpha behaviour.
