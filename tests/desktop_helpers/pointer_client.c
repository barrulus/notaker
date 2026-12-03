/* NoTaker's test-only virtual pointer driver. Written for this repository.
 * Usage: notaker-pointer-client WIDTH HEIGHT move X Y pause MS click 272
 * Uses the separately licensed wlr virtual-pointer protocol fixture.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

struct globals {
    struct wl_seat* seat;
    struct zwlr_virtual_pointer_manager_v1* manager;
};

static void capabilities(void* data, struct wl_seat* seat, uint32_t value) {
    (void)data;
    (void)seat;
    (void)value;
}
static const struct wl_seat_listener seat_listener = {.capabilities = capabilities};

static void advertised(void* data, struct wl_registry* registry, uint32_t name,
                       const char* interface, uint32_t version) {
    (void)version;
    struct globals* globals = data;
    if (!globals->seat && strcmp(interface, wl_seat_interface.name) == 0) {
        globals->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
        wl_seat_add_listener(globals->seat, &seat_listener, NULL);
    } else if (!globals->manager &&
               strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
        globals->manager =
            wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
    }
}

static void withdrawn(void* data, struct wl_registry* registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}
static const struct wl_registry_listener registry_listener = {.global = advertised,
                                                              .global_remove = withdrawn};

static void usage(FILE* output) {
    fputs(
        "Usage: notaker-pointer-client WIDTH HEIGHT COMMAND...\n"
        "  move X Y | relative DX DY | press BUTTON | release BUTTON | click BUTTON\n"
        "  pause MILLISECONDS | axis horizontal|vertical DELTA\n"
        "  axis-stop horizontal|vertical | notch -1|1 | notch-horizontal -1|1\n"
        "Coordinates are unsigned within WIDTH/HEIGHT; buttons are evdev codes (left=272).\n",
        output);
}

static const char* argument(int argc, char** argv, int* index) {
    if (*index >= argc) {
        fputs("pointer-client: missing command argument\n", stderr);
        exit(2);
    }
    return argv[(*index)++];
}

static uint32_t number(const char* text) {
    char* end;
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (!*text || *text == '-' || *end || errno || value > UINT32_MAX) {
        fprintf(stderr, "pointer-client: invalid unsigned integer: %s\n", text);
        exit(2);
    }
    return (uint32_t)value;
}

static double decimal(const char* text) {
    char* end;
    errno = 0;
    double value = strtod(text, &end);
    if (!*text || *end || errno || !isfinite(value) || fabs(value) > 1000000) {
        fprintf(stderr, "pointer-client: invalid motion/axis value: %s\n", text);
        exit(2);
    }
    return value;
}

static uint32_t axis(const char* text) {
    if (strcmp(text, "horizontal") == 0)
        return WL_POINTER_AXIS_HORIZONTAL_SCROLL;
    if (strcmp(text, "vertical") == 0)
        return WL_POINTER_AXIS_VERTICAL_SCROLL;
    fprintf(stderr, "pointer-client: invalid axis: %s\n", text);
    exit(2);
}

static uint32_t timestamp(void) {
    static uint32_t previous;
    static int initialized;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) {
        perror("clock_gettime");
        exit(1);
    }
    uint32_t value = (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
    if (initialized && (int32_t)(value - previous) <= 0)
        value = previous + 1;
    previous = value;
    initialized = 1;
    return value;
}

static void synchronize(struct wl_display* display, struct zwlr_virtual_pointer_v1* pointer) {
    zwlr_virtual_pointer_v1_frame(pointer);
    if (wl_display_roundtrip(display) < 0) {
        fputs("pointer-client: compositor connection failed\n", stderr);
        exit(1);
    }
}

static void pause_ms(uint32_t milliseconds) {
    struct timespec remaining = {(time_t)(milliseconds / 1000),
                                 (long)(milliseconds % 1000) * 1000000};
    while (nanosleep(&remaining, &remaining) < 0)
        if (errno != EINTR) {
            perror("nanosleep");
            exit(1);
        }
}

int main(int argc, char** argv) {
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout);
        return 0;
    }
    if (argc < 4) {
        usage(stderr);
        return 2;
    }
    uint32_t width = number(argv[1]), height = number(argv[2]);
    if (!width || !height) {
        fputs("pointer-client: extents must be positive\n", stderr);
        return 2;
    }
    struct wl_display* display = wl_display_connect(NULL);
    if (!display) {
        fputs("pointer-client: cannot connect to WAYLAND_DISPLAY\n", stderr);
        return 1;
    }
    struct globals globals = {0};
    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &globals);
    if (wl_display_roundtrip(display) < 0 || !globals.manager) {
        fputs("pointer-client: compositor does not provide wlr virtual pointer protocol\n", stderr);
        wl_display_disconnect(display);
        return 1;
    }
    struct zwlr_virtual_pointer_v1* pointer =
        zwlr_virtual_pointer_manager_v1_create_virtual_pointer(globals.manager, globals.seat);
    synchronize(display, pointer);
    int index = 3;
    while (index < argc) {
        const char* command = argument(argc, argv, &index);
        if (strcmp(command, "move") == 0) {
            uint32_t x = number(argument(argc, argv, &index));
            uint32_t y = number(argument(argc, argv, &index));
            if (x > width || y > height) {
                fputs("pointer-client: position is outside the declared extent\n", stderr);
                return 2;
            }
            zwlr_virtual_pointer_v1_motion_absolute(pointer, timestamp(), x, y, width, height);
        } else if (strcmp(command, "relative") == 0) {
            double x = decimal(argument(argc, argv, &index));
            double y = decimal(argument(argc, argv, &index));
            zwlr_virtual_pointer_v1_motion(pointer, timestamp(), wl_fixed_from_double(x),
                                           wl_fixed_from_double(y));
        } else if (strcmp(command, "pause") == 0) {
            pause_ms(number(argument(argc, argv, &index)));
        } else if (strcmp(command, "press") == 0 || strcmp(command, "release") == 0 ||
                   strcmp(command, "click") == 0) {
            uint32_t button = number(argument(argc, argv, &index));
            int release = strcmp(command, "release") == 0;
            zwlr_virtual_pointer_v1_button(
                pointer, timestamp(), button,
                release ? WL_POINTER_BUTTON_STATE_RELEASED : WL_POINTER_BUTTON_STATE_PRESSED);
            if (strcmp(command, "click") == 0) {
                synchronize(display, pointer);
                zwlr_virtual_pointer_v1_button(pointer, timestamp(), button,
                                               WL_POINTER_BUTTON_STATE_RELEASED);
            }
        } else if (strcmp(command, "axis") == 0 || strcmp(command, "axis-stop") == 0) {
            uint32_t orientation = axis(argument(argc, argv, &index));
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_FINGER);
            if (strcmp(command, "axis-stop") == 0)
                zwlr_virtual_pointer_v1_axis_stop(pointer, timestamp(), orientation);
            else
                zwlr_virtual_pointer_v1_axis(
                    pointer, timestamp(), orientation,
                    wl_fixed_from_double(decimal(argument(argc, argv, &index))));
        } else if (strcmp(command, "notch") == 0 || strcmp(command, "notch-horizontal") == 0) {
            double direction = decimal(argument(argc, argv, &index));
            if (direction != 1 && direction != -1) {
                fputs("pointer-client: notch must be -1 or 1\n", stderr);
                return 2;
            }
            uint32_t orientation = strcmp(command, "notch") == 0
                                       ? WL_POINTER_AXIS_VERTICAL_SCROLL
                                       : WL_POINTER_AXIS_HORIZONTAL_SCROLL;
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(pointer, timestamp(), orientation,
                                                  wl_fixed_from_double(direction * 15),
                                                  (int32_t)direction);
        } else {
            fprintf(stderr, "pointer-client: unknown command: %s\n", command);
            return 2;
        }
        synchronize(display, pointer);
    }
    zwlr_virtual_pointer_v1_destroy(pointer);
    zwlr_virtual_pointer_manager_v1_destroy(globals.manager);
    if (globals.seat)
        wl_seat_destroy(globals.seat);
    wl_registry_destroy(registry);
    wl_display_flush(display);
    wl_display_disconnect(display);
    return 0;
}
