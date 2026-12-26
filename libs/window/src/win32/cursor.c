/* Win32 native cursor creation, selection and DPI scaling. */
#include "win32/internal.h"

/* optics_window_cursor → system cursor handle. LoadCursor(NULL, …) returns shared
 * system cursors that must not be destroyed, so this is cheap to call
 * per frame. */
static HCURSOR w32_cursor_handle(optics_window_cursor c) {
    switch (c) {
    case OPTICS_WINDOW_CURSOR_TEXT:
        return LoadCursorW(nullptr, IDC_IBEAM);
    case OPTICS_WINDOW_CURSOR_POINTER:
        return LoadCursorW(nullptr, IDC_HAND);
    case OPTICS_WINDOW_CURSOR_BUSY:
        return LoadCursorW(nullptr, IDC_WAIT);
    case OPTICS_WINDOW_CURSOR_CROSSHAIR:
        return LoadCursorW(nullptr, IDC_CROSS);
    case OPTICS_WINDOW_CURSOR_NOT_ALLOWED:
        return LoadCursorW(nullptr, IDC_NO);
    case OPTICS_WINDOW_CURSOR_RESIZE_EW:
        return LoadCursorW(nullptr, IDC_SIZEWE);
    case OPTICS_WINDOW_CURSOR_RESIZE_NS:
        return LoadCursorW(nullptr, IDC_SIZENS);
    case OPTICS_WINDOW_CURSOR_GRAB:
        return LoadCursorW(nullptr, IDC_HAND); /* Win32 has no stock open-hand cursor */
    case OPTICS_WINDOW_CURSOR_GRABBING:
        return LoadCursorW(nullptr, IDC_SIZEALL); /* Win32 has no stock closed-hand cursor */
    case OPTICS_WINDOW_CURSOR_RESIZE_NWSE:
        return LoadCursorW(nullptr, IDC_SIZENWSE);
    case OPTICS_WINDOW_CURSOR_RESIZE_NESW:
        return LoadCursorW(nullptr, IDC_SIZENESW);
    case OPTICS_WINDOW_CURSOR_MOVE:
        return LoadCursorW(nullptr, IDC_SIZEALL);
    case OPTICS_WINDOW_CURSOR_ZOOM_IN:
    case OPTICS_WINDOW_CURSOR_ZOOM_OUT:
        return LoadCursorW(nullptr, IDC_CROSS);
    case OPTICS_WINDOW_CURSOR_HIDDEN:
        return nullptr;
    case OPTICS_WINDOW_CURSOR_COPY: /* No stock copy cursor outside OLE drag. */
    case OPTICS_WINDOW_CURSOR_DEFAULT:
    default:
        return LoadCursorW(nullptr, IDC_ARROW);
    }
}

struct cursor_resource {
    HCURSOR handles[OPTICS_WINDOW_CURSOR_MAX_SCALE];
    uint32_t count, width, height;
    HCURSOR resized;
    float scale;
};

static void release_handle(HCURSOR handle) {
    if (!handle)
        return;
    if (GetCursor() == handle)
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    DestroyCursor(handle);
    optics_window_process_release("HCURSOR");
}

static void w32_destroy_cursor(cursor_resource *image) {
    for (uint32_t i = 0; i < image->count; ++i)
        release_handle(image->handles[i]);
    release_handle(image->resized);
    free(image);
}

static HCURSOR w32_make_cursor(const optics_window_cursor_image_opts *opts, uint32_t density) {
    const int w = (int)(opts->width * density), h = (int)(opts->height * density);
    BITMAPINFO bitmap = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                       .biWidth = w,
                                       .biHeight = -h,
                                       .biPlanes = 1,
                                       .biBitCount = 32,
                                       .biCompression = BI_RGB}};
    void *pixels = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!color)
        return nullptr;
    memcpy(pixels, opts->variants[density - 1], opts->byte_counts[density - 1]);
    /* Windows falls back to AND/XOR for an entirely transparent bitmap.
     * A set mask bit preserves the background at transparent pixels. */
    size_t stride = ((size_t)w + 15) / 16 * 2;
    uint8_t *bits = calloc((size_t)h, stride);
    HCURSOR handle = nullptr;
    if (bits) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (!((uint8_t *)pixels)[4 * ((size_t)y * w + x) + 3])
                    bits[y * stride + x / 8] |= (uint8_t)(0x80u >> (x % 8));
        HBITMAP mask = CreateBitmap(w, h, 1, 1, bits);
        free(bits);
        if (mask) {
            ICONINFO info = {.fIcon = FALSE,
                             .xHotspot = opts->hotspot_x * density,
                             .yHotspot = opts->hotspot_y * density,
                             .hbmColor = color,
                             .hbmMask = mask};
            handle = (HCURSOR)CreateIconIndirect(&info);
            DeleteObject(mask);
        }
    }
    DeleteObject(color);
    if (handle)
        optics_window_process_acquire("HCURSOR");
    return handle;
}

static cursor_resource *w32_create_cursor(const optics_window_cursor_image_opts *opts,
                                          int32_t bytes) {
    (void)bytes;
    cursor_resource *image = calloc(1, sizeof *image);
    if (!image)
        return nullptr;
    image->width = opts->width;
    image->height = opts->height;
    for (uint32_t i = 0; i < opts->count; ++i) {
        image->handles[i] = w32_make_cursor(opts, i + 1);
        if (!image->handles[i]) {
            w32_destroy_cursor(image);
            return nullptr;
        }
        image->count++;
    }
    return image;
}

HCURSOR w32_current_cursor(cursor_selection selected, float scale) {
    cursor_resource *image = selected.image;
    if (!image)
        return w32_cursor_handle(selected.shape);
    uint32_t density = optics_window_cursor_density(image->count, scale);
    HCURSOR source = image->handles[density - 1];
    if (scale == (float)density || scale <= 0)
        return source;
    /* Cache the fractional-DPI copy across WM_SETCURSOR and tool switches.
     * CopyImage scales the hotspot along with the image. */
    if (scale != image->scale) {
        release_handle(image->resized);
        image->scale = scale;
        double w = image->width * (double)scale, h = image->height * (double)scale;
        image->resized =
            w <= INT_MAX && h <= INT_MAX
                ? (HCURSOR)CopyImage(source, IMAGE_CURSOR, (int)round(w), (int)round(h), 0)
                : nullptr;
        if (image->resized)
            optics_window_process_acquire("HCURSOR");
    }
    return image->resized ? image->resized : source;
}

void w32_apply_cursor(cursor_selection selected) {
    w32_platform *pl = w32_active_platform();
    if (pl && pl->cursor_inside)
        SetCursor(w32_current_cursor(selected, pl->scale));
}

void w32_cursor_begin(void) {
    optics_window_cursor_begin(
        (cursor_backend){w32_create_cursor, w32_destroy_cursor, w32_apply_cursor});
}
