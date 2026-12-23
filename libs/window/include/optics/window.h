/*
 * window.h — umbrella header for liboptics_window.
 *
 * Pulls in the cross-platform windowing loop, event/host seams, display
 * pacing, theme query, file dialog, drag-and-drop, and accessibility
 * transport. Per-platform backends are selected at build time (Wayland,
 * Win32, or Cocoa — ADR-0044/0056/0202) behind one public signature.
 *
 * Architecture and boundary decisions:
 *   - window depends only on gfx and must never include a UI header
 *     (ADR-0166). It drives any consumer through the optics_window_ui_host
 *     seam (<optics/window/host.h>), which liboptics_app implements over
 *     liboptics_ui (ADR-0172).
 *   - Theme query reads and watches the system color scheme (portal /
 *     libsystemd on Wayland, registry + WM_SETTINGCHANGE on Win32, KVO on
 *     Cocoa). File dialogs use xdg-desktop-portal, IFileOpen/SaveDialog,
 *     and NSOpen/SavePanel. Accessibility bridges expose the semantic tree
 *     via AT-SPI on Linux, UI Automation on Windows, and NSAccessibility on
 *     macOS.
 *   - See docs/ for the architecture, ADR, and reference documentation.
 */
#ifndef OPTICS_WINDOW_H
#define OPTICS_WINDOW_H

#include <optics/window/a11y.h>
#include <optics/window/a11y_prefs.h>
#include <optics/window/capability.h>
#include <optics/window/cursor.h>
#include <optics/window/dnd.h>
#include <optics/window/event.h>
#include <optics/window/file_dialog.h>
#include <optics/window/headless.h>
#include <optics/window/host.h>
#include <optics/window/loop.h>
#include <optics/window/state.h>
#include <optics/window/theme.h>

#endif /* OPTICS_WINDOW_H */
