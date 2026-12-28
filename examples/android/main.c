/* Tap the overlapping screens in the top left or press R to rotate.
 * Touch elsewhere to move the light. */
#include <optics/gfx/canvas.h>
#include <optics/window.h>
#include <optics/window/android.h>
#ifdef OPTICS_HAVE_APP
#include <optics/app.h>
#endif

#include <android/log.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <math.h>
#include <string.h>

/* Only persist a small UI preference. Never serialize input, pointers or
 * graphics handles into the framework's instance-state bundle. */
typedef struct demo_state {
    uint32_t version, rotations;
} demo_state;

typedef struct demo {
    ANativeActivity *activity;
    int64_t start;
    float x, y;
    bool touching, editing;
    demo_state state;
#ifdef OPTICS_HAVE_APP
    char name[256];
#endif
} demo;

static const void *save_state(size_t *size, void *user) {
    const demo *scene = user;
    *size = sizeof scene->state;
    return &scene->state;
}

/* Change this Activity only. No write to system settings is required. */
static void rotate(demo *scene) {
    int32_t width, height;
    if (!optics_window_get_geometry(&width, &height))
        return;
    JavaVM *vm = scene->activity->vm;
    JNIEnv *env = nullptr;
    const bool attach = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) == JNI_EDETACHED;
    if (attach && (*vm)->AttachCurrentThread(vm, &env, nullptr) != JNI_OK)
        return;
    if (!env)
        return;
    jobject activity = scene->activity->clazz;
    jclass cls = (*env)->GetObjectClass(env, activity);
    if (cls) {
        jmethodID method = (*env)->GetMethodID(env, cls, "setRequestedOrientation", "(I)V");
        if (method) {
            /* ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE / PORTRAIT */
            const jint orientation = height > width ? 0 : 1;
            (*env)->CallVoidMethod(env, activity, method, orientation);
            if (!(*env)->ExceptionCheck(env)) {
                ++scene->state.rotations;
                __android_log_print(ANDROID_LOG_INFO, "Optics", "demo rotation requested count=%u",
                                    scene->state.rotations);
            }
        }
        (*env)->DeleteLocalRef(env, cls);
    }
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        __android_log_write(ANDROID_LOG_WARN, "Optics", "Unable to request rotation");
    }
    if (attach)
        (*vm)->DetachCurrentThread(vm);
}

static optics_window_event_disposition event(optics_window_event *ev, void *user) {
    demo *scene = user;
    if (ev->type == OPTICS_WINDOW_EVENT_KEY && ev->keyboard.key == 'r' && !scene->editing) {
        if (ev->keyboard.pressed && !ev->keyboard.repeat)
            rotate(scene);
        return OPTICS_WINDOW_EVENT_DROP;
    }
    if (ev->type == OPTICS_WINDOW_EVENT_RESIZE)
        scene->touching = false;
    if (ev->type == OPTICS_WINDOW_EVENT_POINTER_BUTTON) {
        scene->touching = ev->button.pressed;
        scene->x = ev->button.x;
        scene->y = ev->button.y;
        if (scene->touching && scene->x < 84 && scene->y < 96) {
            scene->touching = false;
            rotate(scene);
        }
    } else if (ev->type == OPTICS_WINDOW_EVENT_POINTER_MOVE) {
        scene->x = ev->pointer.x;
        scene->y = ev->pointer.y;
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

static void draw(optics_gfx_encoder *enc, optics_gfx_geometry g, optics_gfx_brush brush) {
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &brush});
}

static void record(optics_gfx_encoder *enc, float scale, void *user) {
    demo *scene = user;
    int32_t width, height;
    if (!optics_window_get_geometry(&width, &height))
        return;
    const float w = (float)width, h = (float)height;
#ifdef OPTICS_HAVE_APP
    const bool side_by_side = w > h && w >= 500.0f;
    const float cx = w * (side_by_side ? 0.32f : 0.50f);
    optics_gfx_rect safe = {0, 0, w, h};
    (void)optics_window_android_content_rect(&safe);
    const float cy = side_by_side ? h * 0.50f : safe.y + fmaxf(42, (safe.h - 156) * 0.5f);
    const float radius = side_by_side ? fminf(w * 0.17f, h * 0.29f)
                                      : fminf(w * 0.36f, fmaxf(12, (safe.h - 174) * 0.37f));
#else
    const float cx = w * 0.5f, cy = h * 0.5f;
    const float radius = fminf(w, h) * 0.34f;
#endif
    const double seconds = (optics_window_now_ns() - scene->start) * 1e-9;
    const float phase =
        (float)fmod(seconds * 0.46 + (scene->state.rotations % 12) * 0.52359878, 6.28318530718);

    optics_gfx_encoder_save(enc);
    optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){scale, scale});
    const optics_gfx_gradient_stop sky[] = {
        {0.0f, optics_gfx_color_rgba(27, 43, 86, 255)},
        {1.0f, optics_gfx_color_rgba(7, 10, 28, 255)},
    };
    draw(enc, optics_gfx_geom_rect((optics_gfx_rect){0, 0, w, h}),
         optics_gfx_brush_radial_gradient((optics_gfx_point){cx, cy}, fmaxf(w, h) * 0.62f, sky, 2));

    const optics_gfx_brush mint = optics_gfx_brush_solid(optics_gfx_color_rgba(119, 251, 210, 255));
    const optics_gfx_brush white =
        optics_gfx_brush_solid(optics_gfx_color_rgba(235, 245, 255, 255));
    const optics_gfx_brush gold = optics_gfx_brush_solid(optics_gfx_color_rgba(255, 176, 79, 255));
    const optics_gfx_gradient_stop planet[] = {
        {0.0f, optics_gfx_color_rgba(124, 246, 242, 255)},
        {0.52f, optics_gfx_color_rgba(78, 135, 254, 255)},
        {1.0f, optics_gfx_color_rgba(62, 22, 127, 255)},
    };
    const optics_gfx_point light =
        scene->touching ? (optics_gfx_point){scene->x, scene->y}
                        : (optics_gfx_point){cx - radius * 0.19f, cy - radius * 0.26f};
    draw(enc, optics_gfx_geom_circle(cx, cy, radius * 0.50f),
         optics_gfx_brush_radial_gradient(light, radius * 0.88f, planet, 3));

    for (int orbit = 1; orbit <= 3; ++orbit) {
        const float r = radius * (0.54f + 0.18f * orbit);
        optics_gfx_geometry ring = optics_gfx_geom_circle(cx, cy, r);
        ring.stroke.width = 1.0f;
        draw(enc, ring, optics_gfx_brush_solid(optics_gfx_color_rgba(162, 205, 250, 84)));
        const float angle = phase * (4 - orbit) + 2.1f * orbit;
        draw(enc,
             optics_gfx_geom_circle(cx + r * cosf(angle), cy + r * sinf(angle),
                                    radius * (0.04f + 0.013f * orbit)),
             orbit == 1   ? white
             : orbit == 2 ? gold
                          : mint);
    }
    if (scene->touching)
        draw(enc, optics_gfx_geom_circle(scene->x, scene->y, 10), white);

    /* An asymmetric orientation marker and rotation control. */
    optics_gfx_geometry phone = optics_gfx_geom_rrect((optics_gfx_rect){30, 44, 20, 33},
                                                      optics_gfx_corner_radii_uniform(4), 0);
    phone.stroke.width = 2;
    draw(enc, phone, white);
    draw(enc,
         optics_gfx_geom_rrect((optics_gfx_rect){39, 59, 32, 20},
                               optics_gfx_corner_radii_uniform(4), 0),
         mint);
    draw(enc, optics_gfx_geom_circle(65, 69, 2), optics_gfx_brush_solid(sky[1].color));
    optics_gfx_encoder_restore(enc);
    optics_window_request_animation_frame();
}

#ifdef OPTICS_HAVE_APP
static void build(optics_ui *ui, const optics_ui_input *in, void *user) {
    demo *scene = user;
    optics_gfx_rect safe = {0, 0, in->display_size.x, in->display_size.y};
    (void)optics_window_android_content_rect(&safe);
    const bool compact = safe.h < 166;
    const bool wide = in->display_size.x > in->display_size.y && in->display_size.x >= 500.0f;
    optics_ui_column_begin(
        ui, &(optics_ui_layout_opts){
                .box = {.flex = 1.0f},
                .align = wide || compact ? OPTICS_UI_CENTER : OPTICS_UI_END,
                .cross = OPTICS_UI_CENTER,
                .padding = {.left = wide ? 0.52f * in->display_size.x : safe.x,
                            .right = fmaxf(0, in->display_size.x - safe.x - safe.w),
                            .top = safe.y,
                            .bottom = fmaxf(0, in->display_size.y - safe.y - safe.h) +
                                      (wide || compact ? 0 : 32)},
                .gap = 12,
            });
    if (!compact)
        optics_ui_label(
            ui, &(optics_ui_label_opts){.text = "Optics   /   Vulkan 1.3   /   星轨", .size = 18});
    const optics_ui_response field =
        optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                                   .box = {.id = "Orbit name", .width = 210, .height = 48},
                                   .placeholder = "Name your orbit",
                                   .buf = scene->name,
                                   .cap = sizeof scene->name,
                                   .submit_on_enter = true,
                               });
    scene->editing = field.focused && !field.submitted;
    if (field.submitted)
        optics_ui_set_focus(ui, 0);
    if (safe.h >= 112 && optics_ui_button(ui,
                                          &(optics_ui_button_opts){
                                              .label = "Rotate   旋转",
                                              .variant = OPTICS_UI_BUTTON_PRIMARY,
                                              .box = {.width = 144, .height = 48},
                                          })
                             .clicked) {
        optics_ui_set_focus(ui, 0);
        rotate(user);
    }
    optics_ui_close(ui);
}
#endif

void android_main(struct android_app *app) {
#ifndef NDEBUG
    /* Keep the animated test scene visible during unattended pixel probes.
     * A window flag cannot wake a locked device and ends with visibility. */
    ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
#endif
    demo scene = {.activity = app->activity, .start = optics_window_now_ns()};
    scene.state.version = 1;
    if (app->savedState && app->savedStateSize == sizeof(demo_state)) {
        demo_state saved;
        memcpy(&saved, app->savedState, sizeof saved);
        if (saved.version == scene.state.version) {
            scene.state = saved;
            __android_log_print(ANDROID_LOG_INFO, "Optics", "demo state restored rotations=%u",
                                saved.rotations);
        }
    }
    optics_window_android_bind(&(optics_window_android_opts){
        .app = app, .save_state = save_state, .user = &scene, .recover_device = true});
#ifdef OPTICS_HAVE_APP
    const int result = optics_app_run(&(optics_app_opts){
        .dark = true,
        .on_event = event,
        .record = record,
        .build = build,
        .user = &scene,
    });
#else
    const int result = optics_window_run(&(optics_window_opts){
        .on_event = event,
        .record = record,
        .user = &scene,
    });
#endif
    if (result)
        __android_log_print(ANDROID_LOG_ERROR, "Optics", "window loop failed (%d)", result);
}
