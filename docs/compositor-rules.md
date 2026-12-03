# Scratch workspace rules

NoTaker sets `notaker-scratch` before its scratch window maps. Main windows use `notaker`. The separate desktop entries are `notaker-scratch.desktop` and `notaker.desktop`. Launch with `notaker --scratch`, optionally supplying `--library PATH` consistently with your main launcher.

## Umbriel

For an existing workspace named `scratch`:

```toml
[[window_rule]]
match.app_id = "^notaker-scratch$"
default_workspace = "scratch"
default_floating = true
```

For a configured Umbriel scratchpad instead of a workspace:

```toml
[[scratchpad]]
name = "notes"

[[window_rule]]
match.app_id = "^notaker-scratch$"
default_scratchpad = "notes"
default_floating = true
```

Workspace and scratchpad placement are alternative policies. Inspect actual windows with `umbriel windows --json`. These examples follow the local Umbriel [window-rule documentation](../../umbriel/docs/user/window-rules.md).

## niri

For an existing named workspace `scratch`:

```kdl
window-rule {
    match app-id="^notaker-scratch$"
    open-on-workspace "scratch"
    open-floating true
}
```

Inspect the ID with `niri msg pick-window`. The destination workspace must exist; niri documents fallback placement when it does not. See [niri window rules](https://niri-wm.github.io/niri/Configuration%3A-Window-Rules.html).

## Launch and focus

A launch for an already-open library forwards its request to the owning process. If a scratch window already exists, NoTaker requests activation using the launch token when available; focus and workspace switching remain compositor decisions. It does not change the main window's identity or retag it as scratch. Configure compositor shortcuts to call the scratch launcher or reveal its workspace/scratchpad as desired.
