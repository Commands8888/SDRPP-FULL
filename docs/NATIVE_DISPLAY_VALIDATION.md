# Native Wayland and X11 validation

## Automated coverage

The Linux CI build on Ubuntu Noble runs these display checks:

- GLFW monitor-selection geometry tests, including overlap, nearest-screen and deterministic tie cases.
- X11 under Xvfb with Openbox as a real EWMH window manager. The GUI integration exercises resize, maximize/restore, fullscreen/restore, decoration/resizable hints and clipboard round-trip.
- Native Wayland under Weston headless at 2x scale. The GUI integration exercises the same window-state and clipboard paths and verifies the existing logical-layout / physical-font / framebuffer DPI split.
- Both the normal Radio GUI mode-switch test and the existing audio-continuity/NR checks remain in the build pipeline.

These checks are complementary: Xvfb alone is not a window manager, and Weston headless is not a full desktop environment.

## Run inside a real desktop session

After building SDRPP-FULL, run:

```bash
bash scripts/test_native_display_session.sh build
```

The script detects the current `XDG_SESSION_TYPE` and executes the GUI smoke tests against the actual active compositor/window manager, without starting Xvfb or a nested compositor. This is the path for validating GNOME/Mutter, KDE Plasma/KWin, Cinnamon, Sway and other wlroots-based sessions.

For scale-specific runs, set the expected GLFW values before invoking the underlying GUI test. For example:

```bash
SDRPP_EXPECT_CONTENT_SCALE=1.50 \
SDRPP_EXPECT_LAYOUT_SCALE=1.00 \
SDRPP_EXPECT_FONT_RASTER_SCALE=1.50 \
SDRPP_EXPECT_FRAMEBUFFER_SCALE=1.50 \
bash scripts/test_radio_gui_modes.sh build window wayland
```

Repeat after setting the desktop display scale to 100%, 125%, 150% and 175%, and with the window moved between displays configured at different scales. The observed values are printed in the GUI log and the optional expectation variables make a selected configuration a pass/fail check.

## Coverage boundaries

The repository CI does not emulate GNOME Shell/Mutter, KDE Plasma/KWin, Cinnamon Wayland, or Sway as complete desktop sessions. Those must be run with the active-session script on the respective desktop. Fractional scaling and mixed-DPI behavior also depend on the compositor's advertised protocols and the connected display arrangement; Weston headless's current automated profile is an integer 2x scale.

The current GUI has no application-level file-drop workflow, so file drag-and-drop is not claimed as a validated SDRPP-FULL feature. The display tests above cover the GLFW window/input/clipboard integration that the application currently uses.
