/* Debug APK only. Interpose at the gfx ABI so every real frame still owns
 * a complete acquire/submit/present sequence. A synthetic result exercises
 * the host's recovery without provoking a GPU reset on the test device. */
#include <jni.h>
#include <optics/gfx/core.h>
#include <stdatomic.h>

optics_gfx_result __real_optics_gfx_device_create(const optics_gfx_device_desc *,
                                                  optics_gfx_device **);
optics_gfx_result __real_optics_gfx_surface_create(optics_gfx_device *,
                                                   const optics_gfx_surface_desc *,
                                                   optics_gfx_surface **);
optics_gfx_result __real_optics_gfx_frame_present(optics_gfx_frame *);

static _Atomic(optics_gfx_result) fault;
static atomic_uint devices, surfaces, presented_devices, presented_surfaces;

optics_gfx_result __wrap_optics_gfx_device_create(const optics_gfx_device_desc *desc,
                                                  optics_gfx_device **out) {
    const optics_gfx_result result = __real_optics_gfx_device_create(desc, out);
    if (result == OPTICS_GFX_OK)
        ++devices;
    return result;
}

optics_gfx_result __wrap_optics_gfx_surface_create(optics_gfx_device *device,
                                                   const optics_gfx_surface_desc *desc,
                                                   optics_gfx_surface **out) {
    const optics_gfx_result result = __real_optics_gfx_surface_create(device, desc, out);
    if (result == OPTICS_GFX_OK)
        ++surfaces;
    return result;
}

optics_gfx_result __wrap_optics_gfx_frame_present(optics_gfx_frame *frame) {
    optics_gfx_result result = __real_optics_gfx_frame_present(frame);
    if (result == OPTICS_GFX_OK)
        result = atomic_exchange(&fault, OPTICS_GFX_OK);
    if (result == OPTICS_GFX_OK) {
        atomic_store(&presented_devices, atomic_load(&devices));
        atomic_store(&presented_surfaces, atomic_load(&surfaces));
    }
    return result;
}

JNIEXPORT void JNICALL Java_org_optics_window_OpticsChecks_inject(JNIEnv *env, jclass cls,
                                                                  jboolean device) {
    atomic_store(&fault,
                 device ? OPTICS_GFX_ERROR_DEVICE_LOST : OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST);
}

JNIEXPORT jboolean JNICALL Java_org_optics_window_OpticsChecks_presented(JNIEnv *env, jclass cls,
                                                                         jint expected_devices,
                                                                         jint expected_surfaces) {
    return atomic_load(&presented_devices) == (unsigned)expected_devices &&
           atomic_load(&presented_surfaces) == (unsigned)expected_surfaces;
}
