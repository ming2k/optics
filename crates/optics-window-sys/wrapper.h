/*
 * Bindgen translation unit for the window bindings.
 *
 * Pulls the full public surface of liboptics_window. window depends on gfx only; its
 * pkg-config `Requires: optics-gfx` propagates the gfx include path.
 */
#include <optics/window.h>
#ifdef __ANDROID__
#include <optics/window/android.h>
#endif
