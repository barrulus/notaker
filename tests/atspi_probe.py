#!/usr/bin/env python3
"""Drive the real libatspi client against the private desktop's NoTaker bridge."""

import argparse
import ctypes as ct
import json
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    api = ct.CDLL(args.library)
    ptr, integer = ct.c_void_p, ct.c_int

    def bind(name, result, *arguments):
        function = getattr(api, name)
        function.restype, function.argtypes = result, list(arguments)
        return function

    init = bind("atspi_init", integer)
    desktop = bind("atspi_get_desktop", ptr, integer)
    count = bind("atspi_accessible_get_child_count", integer, ptr, ptr)
    child = bind("atspi_accessible_get_child_at_index", ptr, ptr, integer, ptr)
    name = bind("atspi_accessible_get_name", ct.c_char_p, ptr, ptr)
    role = bind("atspi_accessible_get_role_name", ct.c_char_p, ptr, ptr)
    clear_cache = bind("atspi_accessible_clear_cache", None, ptr)
    get_text = bind("atspi_accessible_get_text_iface", ptr, ptr)
    get_editable = bind("atspi_accessible_get_editable_text_iface", ptr, ptr)
    text_read = bind("atspi_text_get_text", ct.c_char_p, ptr, integer, integer, ptr)
    text_count = bind("atspi_text_get_character_count", integer, ptr, ptr)
    set_text = bind(
        "atspi_editable_text_set_text_contents", integer, ptr, ct.c_char_p, ptr
    )
    set_caret = bind("atspi_text_set_caret_offset", integer, ptr, integer, ptr)
    get_caret = bind("atspi_text_get_caret_offset", integer, ptr, ptr)
    get_action = bind("atspi_accessible_get_action_iface", ptr, ptr)
    action = bind("atspi_action_do_action", integer, ptr, integer, ptr)
    require = lambda valid, message: (
        None if valid else (_ for _ in ()).throw(RuntimeError(message))
    )
    require(init() == 0, "libatspi initialization failed")
    nodes = []

    def walk(node, depth=0):
        if not node or depth > 8:
            return
        # This standalone ctypes probe has no GLib event loop consuming cache
        # invalidations. Explicitly refresh dynamic popup descendants.
        clear_cache(node)
        nodes.append(
            (
                node,
                (name(node, None) or b"").decode(),
                (role(node, None) or b"").decode(),
            )
        )
        for index in range(min(100, max(0, count(node, None)))):
            walk(child(node, index, None), depth + 1)

    deadline = time.monotonic() + 10
    editor = None
    while time.monotonic() < deadline:
        nodes.clear()
        walk(desktop(0))
        editor = next((p for p, n, _ in nodes if n == "Note editor"), None)
        if editor:
            break
        time.sleep(0.1)
    require(editor, "NoTaker editor did not appear in the real AT-SPI registry")
    text, editable = get_text(editor), get_editable(editor)
    require(text and editable, "Editor lacks Text/EditableText interfaces")
    fixture = "AT-SPI café 日本語\nSecond line"
    require(
        set_text(editable, fixture.encode(), None), "AT-SPI SetTextContents rejected"
    )
    deadline = time.monotonic() + 5
    actual = b""
    while time.monotonic() < deadline:
        actual = text_read(text, 0, -1, None) or b""
        if actual.decode() == fixture:
            break
        time.sleep(0.05)
    require(actual.decode() == fixture, "AT-SPI edited text did not roundtrip")
    require(
        text_count(text, None) == len(fixture),
        "AT-SPI character count used bytes instead of Unicode scalars",
    )
    require(
        text_read(text, 7, 11, None).decode() == "café",
        "AT-SPI text range offsets incorrect",
    )
    require(set_caret(text, 11, None), "AT-SPI caret action rejected")
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline and get_caret(text, None) != 11:
        time.sleep(0.05)
    require(get_caret(text, None) == 11, "AT-SPI caret offset not applied")
    editor_character_count, editor_caret = text_count(text, None), get_caret(text, None)
    editor_nodes = [{"name": n, "role": r} for _, n, r in nodes]
    icon_labels = [
        "Settings",
        "Preview · Ctrl+P",
        "Check code · F5",
        "Format all code blocks · F6",
        "Revision history · Ctrl+H",
        "Rename · F2",
        "Move to notebook",
        "Move to trash",
    ]
    for label in icon_labels:
        require(
            any(n == label for _, n, _ in nodes),
            "Icon button lacks accessible label: " + label,
        )
    settings = next((p for p, n, _ in nodes if n == "Settings"), None)
    require(
        settings and action(get_action(settings), 0, None),
        "AT-SPI Settings action failed",
    )

    def activate_label(label):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            nodes.clear()
            walk(desktop(0))
            target = next((p for p, n, _ in nodes if n == label), None)
            if target:
                require(
                    action(get_action(target), 0, None),
                    "AT-SPI action failed: " + label,
                )
                return
            time.sleep(0.05)
        raise RuntimeError("Missing AT-SPI control: " + label)

    for label in (
        "Style",
        "Colours and transparency…",
        "Colour set: Dark",
        "Light",
        "Save",
        "Cancel",
        "Cancel",
    ):
        activate_label(label)
    args.output.write_text(
        json.dumps(
            {
                "nodes": editor_nodes,
                "settings_nodes": [{"name": n, "role": r} for _, n, r in nodes],
                "text": fixture,
                "character_count": editor_character_count,
                "caret": editor_caret,
                "theme_action": True,
                "settings_action": True,
                "icon_labels": icon_labels,
            },
            indent=2,
            ensure_ascii=False,
        )
        + "\n"
    )
    print(
        "Real libatspi registry discovery, Unicode text/edit/caret and button actions passed"
    )


if __name__ == "__main__":
    main()
