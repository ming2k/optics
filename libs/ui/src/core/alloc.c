/* UI context storage. A snapshot retains its device independently. */
#include "../../../context_alloc.h"
#include "../internal.h"

void *optics_ui__alloc(optics_ui *ui, size_t bytes) {
    return optics_context_alloc(ui->device, bytes, "ui/core", "host");
}

void optics_ui__free(optics_ui *ui, void *ptr) {
    optics_context_free(ui->device, ptr, "ui/core", "host");
}

static void *arena_alloc(size_t bytes, void *device) {
    return optics_context_alloc(device, bytes, "ui/core", "arena");
}

static void arena_free(void *ptr, void *device) {
    optics_context_free(device, ptr, "ui/core", "arena");
}

optics_gfx_result optics_ui__arena_init(optics_ui *ui, optics_gfx_arena *arena, size_t bytes) {
    const optics_gfx_allocator alloc = {
        .alloc = arena_alloc, .free = arena_free, .user = ui->device};
    return optics_gfx_arena_init(arena, bytes, &alloc);
}

void *optics_ui__alloc_by_device(optics_gfx_device *d, size_t bytes) {
    return optics_context_alloc(d, bytes, "ui/core", "snapshot");
}

void optics_ui__free_by_device(optics_gfx_device *d, void *ptr) {
    optics_context_free(d, ptr, "ui/core", "snapshot");
}
