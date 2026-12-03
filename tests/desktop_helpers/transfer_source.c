// Independent wl_data_device producer for NoTaker integration tests. No application UI code.
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

struct client {
    struct wl_display* display;
    struct wl_compositor* compositor;
    struct wl_shm* shm;
    struct wl_seat* seat;
    struct wl_pointer* pointer;
    struct wl_data_device_manager* manager;
    struct wl_data_device* device;
    struct wl_data_source* source;
    struct xdg_wm_base* shell;
    struct wl_surface* surface;
    struct wl_buffer* buffer;
    const char *mime, *payload;
    size_t size;
    int complete, failed;
};

static void target(void* data, struct wl_data_source* source, const char* mime) {
    (void)data;
    (void)source;
    printf("accepted=%s\n", mime ? mime : "");
    fflush(stdout);
}

static void send_data(void* data, struct wl_data_source* source, const char* mime, int fd) {
    (void)source;
    struct client* c = data;
    size_t sent = 0;
    if (strcmp(mime, c->mime) == 0)
        while (sent < c->size) {
            ssize_t n = write(fd, c->payload + sent, c->size - sent);
            if (n > 0)
                sent += (size_t)n;
            else if (n < 0 && errno == EINTR)
                continue;
            else
                break;
        }
    close(fd);
    printf("sent=%zu\n", sent);
    fflush(stdout);
}

static void cancelled(void* data, struct wl_data_source* source) {
    (void)source;
    struct client* c = data;
    c->complete = 1;
    c->failed = 1;
    puts("cancelled");
    fflush(stdout);
}

static void dropped(void* data, struct wl_data_source* source) {
    (void)data;
    (void)source;
    puts("drop-performed");
    fflush(stdout);
}

static void finished(void* data, struct wl_data_source* source) {
    struct client* c = data;
    c->complete = 1;
    wl_data_source_destroy(source);
    c->source = NULL;
    puts("finished");
    fflush(stdout);
}

static void action(void* data, struct wl_data_source* source, uint32_t value) {
    (void)data;
    (void)source;
    printf("action=%u\n", value);
    fflush(stdout);
}
static const struct wl_data_source_listener source_listener = {target,  send_data, cancelled,
                                                               dropped, finished,  action};

static void enter(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* w, wl_fixed_t x,
                  wl_fixed_t y) {
    (void)d;
    (void)p;
    (void)s;
    (void)w;
    (void)x;
    (void)y;
}

static void leave(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* w) {
    (void)d;
    (void)p;
    (void)s;
    (void)w;
}

static void motion(void* d, struct wl_pointer* p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d;
    (void)p;
    (void)t;
    (void)x;
    (void)y;
}

static void button(void* data, struct wl_pointer* p, uint32_t serial, uint32_t time, uint32_t code,
                   uint32_t state) {
    (void)p;
    (void)time;
    struct client* c = data;
    if (code != 272 || state != WL_POINTER_BUTTON_STATE_PRESSED || c->source)
        return;
    c->source = wl_data_device_manager_create_data_source(c->manager);
    wl_data_source_add_listener(c->source, &source_listener, c);
    wl_data_source_offer(c->source, c->mime);
    wl_data_source_set_actions(c->source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(c->device, c->source, c->surface, NULL, serial);
    puts("started");
    fflush(stdout);
}

static void axis(void* d, struct wl_pointer* p, uint32_t t, uint32_t a, wl_fixed_t v) {
    (void)d;
    (void)p;
    (void)t;
    (void)a;
    (void)v;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = enter, .leave = leave, .motion = motion, .button = button, .axis = axis};

static void caps(void* data, struct wl_seat* seat, uint32_t caps) {
    struct client* c = data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !c->pointer) {
        c->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(c->pointer, &pointer_listener, c);
    }
}
static const struct wl_seat_listener seat_listener = {.capabilities = caps};

static void ping(void* d, struct xdg_wm_base* b, uint32_t serial) {
    (void)d;
    xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener shell_listener = {ping};

static void global(void* data, struct wl_registry* r, uint32_t name, const char* interface,
                   uint32_t version) {
    struct client* c = data;
    if (!strcmp(interface, "wl_compositor"))
        c->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(interface, "wl_shm"))
        c->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(interface, "wl_seat")) {
        c->seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
        wl_seat_add_listener(c->seat, &seat_listener, c);
    } else if (!strcmp(interface, "wl_data_device_manager") && version >= 3)
        c->manager = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
    else if (!strcmp(interface, "xdg_wm_base")) {
        c->shell = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(c->shell, &shell_listener, c);
    }
}

static void removed(void* d, struct wl_registry* r, uint32_t n) {
    (void)d;
    (void)r;
    (void)n;
}
static const struct wl_registry_listener registry_listener = {global, removed};

static void offered(void* d, struct wl_data_device* v, struct wl_data_offer* o) {
    (void)d;
    (void)v;
    wl_data_offer_destroy(o);
}

static void device_enter(void* d, struct wl_data_device* v, uint32_t s, struct wl_surface* w,
                         wl_fixed_t x, wl_fixed_t y, struct wl_data_offer* o) {
    (void)d;
    (void)v;
    (void)s;
    (void)w;
    (void)x;
    (void)y;
    (void)o;
}

static void device_leave(void* d, struct wl_data_device* v) {
    (void)d;
    (void)v;
}

static void device_motion(void* d, struct wl_data_device* v, uint32_t t, wl_fixed_t x,
                          wl_fixed_t y) {
    (void)d;
    (void)v;
    (void)t;
    (void)x;
    (void)y;
}

static void device_drop(void* d, struct wl_data_device* v) {
    (void)d;
    (void)v;
}

static void selection(void* d, struct wl_data_device* v, struct wl_data_offer* o) {
    (void)d;
    (void)v;
    (void)o;
}
static const struct wl_data_device_listener device_listener = {
    offered, device_enter, device_leave, device_motion, device_drop, selection};

static void configure(void* data, struct xdg_surface* s, uint32_t serial) {
    struct client* c = data;
    xdg_surface_ack_configure(s, serial);
    wl_surface_attach(c->surface, c->buffer, 0, 0);
    wl_surface_damage(c->surface, 0, 0, 160, 120);
    wl_surface_commit(c->surface);
    puts("ready");
    fflush(stdout);
}
static const struct xdg_surface_listener surface_listener = {configure};

static void top_configure(void* d, struct xdg_toplevel* t, int32_t w, int32_t h,
                          struct wl_array* s) {
    (void)d;
    (void)t;
    (void)w;
    (void)h;
    (void)s;
}

static void close_top(void* d, struct xdg_toplevel* t) {
    (void)t;
    ((struct client*)d)->complete = 1;
}
static const struct xdg_toplevel_listener top_listener = {.configure = top_configure,
                                                          .close = close_top};

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s MIME PAYLOAD_FILE\n", argv[0]);
        return 2;
    }
    struct client c = {.mime = argv[1]};
    FILE* input = fopen(argv[2], "rb");
    if (!input)
        return 2;
    fseek(input, 0, SEEK_END);
    long size = ftell(input);
    rewind(input);
    if (size < 0 || size > 1024 * 1024)
        return 2;
    char* payload = malloc((size_t)size + 1);
    c.size = fread(payload, 1, (size_t)size, input);
    fclose(input);
    c.payload = payload;
    c.display = wl_display_connect(NULL);
    if (!c.display)
        return 2;
    struct wl_registry* r = wl_display_get_registry(c.display);
    wl_registry_add_listener(r, &registry_listener, &c);
    wl_display_roundtrip(c.display);
    wl_display_roundtrip(c.display);
    if (!c.compositor || !c.shm || !c.seat || !c.manager || !c.shell)
        return 2;
    c.device = wl_data_device_manager_get_data_device(c.manager, c.seat);
    wl_data_device_add_listener(c.device, &device_listener, &c);
    int fd = memfd_create("notaker-dnd", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, 160 * 120 * 4) < 0)
        return 2;
    uint32_t* p = mmap(NULL, 160 * 120 * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED)
        return 2;
    for (int i = 0; i < 160 * 120; i++)
        p[i] = 0xff367f69;
    struct wl_shm_pool* pool = wl_shm_create_pool(c.shm, fd, 160 * 120 * 4);
    c.buffer = wl_shm_pool_create_buffer(pool, 0, 160, 120, 160 * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    c.surface = wl_compositor_create_surface(c.compositor);
    struct xdg_surface* surface = xdg_wm_base_get_xdg_surface(c.shell, c.surface);
    xdg_surface_add_listener(surface, &surface_listener, &c);
    struct xdg_toplevel* top = xdg_surface_get_toplevel(surface);
    xdg_toplevel_add_listener(top, &top_listener, &c);
    xdg_toplevel_set_title(top, "NoTaker file drag source");
    xdg_toplevel_set_app_id(top, "notaker-transfer-source");
    xdg_toplevel_set_min_size(top, 160, 120);
    xdg_toplevel_set_max_size(top, 160, 120);
    wl_surface_commit(c.surface);
    while (!c.complete && wl_display_dispatch(c.display) >= 0) {
    }
    wl_display_disconnect(c.display);
    free(payload);
    return c.failed ? 1 : 0;
}
