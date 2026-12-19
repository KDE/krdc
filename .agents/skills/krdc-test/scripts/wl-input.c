// xdotool-like input for KWin through org_kde_kwin_fake_input (see ../SKILL.md, Wayland).
//   wl-input key [--delay ms] <combo>...   combo: ctrl+w, Return, 105 (X keycode, like xdotool)
//   wl-input type [--delay ms] <text>
//   wl-input move <x> <y>                  absolute, in logical pixels
//   wl-input click <x> <y> [button]        button 1 = left, 2 = middle, 3 = right
#include "fake-input-client-protocol.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

static struct org_kde_kwin_fake_input *fake;
static struct wl_display *display;
static struct xkb_keymap *keymap;
static int delayMs = 80;

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    (void)data;
    if (strcmp(interface, org_kde_kwin_fake_input_interface.name) == 0 && version >= 4) {
        fake = wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, 4);
    }
}
static void global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data, (void)registry, (void)name;
}
static const struct wl_registry_listener registryListener = {global, global_remove};

static void flushAndWait(void)
{
    wl_display_roundtrip(display);
    usleep(delayMs * 1000);
}

static void sendKey(uint32_t evdev, int down)
{
    org_kde_kwin_fake_input_keyboard_key(fake, evdev, down);
    flushAndWait();
}

// evdev code and whether Shift is needed for a keysym, in the default (us) layout.
static int keyFor(xkb_keysym_t sym, uint32_t *evdev, int *shift)
{
    for (xkb_keycode_t kc = xkb_keymap_min_keycode(keymap); kc <= xkb_keymap_max_keycode(keymap); kc++) {
        for (int level = 0; level < 2; level++) {
            const xkb_keysym_t *syms;
            int n = xkb_keymap_key_get_syms_by_level(keymap, kc, 0, level, &syms);
            for (int i = 0; i < n; i++) {
                if (syms[i] == sym) {
                    *evdev = kc - 8;
                    *shift = level;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static xkb_keysym_t symFor(const char *name)
{
    static const char *aliases[][2] = {{"ctrl", "Control_L"}, {"alt", "Alt_L"}, {"shift", "Shift_L"}, {"super", "Super_L"}, {"meta", "Super_L"}};
    for (size_t i = 0; i < sizeof aliases / sizeof aliases[0]; i++) {
        if (strcasecmp(name, aliases[i][0]) == 0) {
            name = aliases[i][1];
        }
    }
    xkb_keysym_t sym = xkb_keysym_from_name(name, XKB_KEYSYM_NO_FLAGS);
    return sym ? sym : xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE);
}

static int combo(char *spec)
{
    uint32_t codes[8];
    int n = 0, shift;
    for (char *part = strtok(spec, "+"); part && n < 8; part = strtok(NULL, "+")) {
        char *end;
        long keycode = strtol(part, &end, 10);
        if (*end == '\0') {
            codes[n++] = keycode - 8;
        } else if (!keyFor(symFor(part), &codes[n++], &shift)) {
            fprintf(stderr, "wl-input: unknown key '%s'\n", part);
            return 1;
        }
    }
    for (int i = 0; i < n; i++) {
        sendKey(codes[i], 1);
    }
    for (int i = n - 1; i >= 0; i--) {
        sendKey(codes[i], 0);
    }
    return 0;
}

static int typeText(const char *text)
{
    for (const char *c = text; *c; c++) {
        uint32_t evdev;
        int shift;
        if (!keyFor(xkb_utf32_to_keysym((unsigned char)*c), &evdev, &shift)) {
            fprintf(stderr, "wl-input: can't type '%c'\n", *c);
            return 1;
        }
        if (shift) {
            sendKey(KEY_LEFTSHIFT, 1);
        }
        sendKey(evdev, 1);
        sendKey(evdev, 0);
        if (shift) {
            sendKey(KEY_LEFTSHIFT, 0);
        }
    }
    return 0;
}

static void move(const char *x, const char *y)
{
    org_kde_kwin_fake_input_pointer_motion_absolute(fake, wl_fixed_from_double(atof(x)), wl_fixed_from_double(atof(y)));
    flushAndWait();
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: wl-input key|type|move|click ...\n");
        return 2;
    }
    display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "wl-input: no Wayland display\n");
        return 1;
    }
    wl_registry_add_listener(wl_display_get_registry(display), &registryListener, NULL);
    wl_display_roundtrip(display);
    if (!fake) {
        fprintf(stderr, "wl-input: compositor has no org_kde_kwin_fake_input v4 (KWin only)\n");
        return 1;
    }
    org_kde_kwin_fake_input_authenticate(fake, "krdc-test", "headless tests");
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    keymap = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);

    const char *cmd = argv[1];
    int i = 2;
    if (i + 1 < argc && strcmp(argv[i], "--delay") == 0) {
        delayMs = atoi(argv[i + 1]);
        i += 2;
    }
    int rc = 0;
    if (strcmp(cmd, "key") == 0) {
        for (; i < argc && rc == 0; i++) {
            rc = combo(argv[i]);
        }
    } else if (strcmp(cmd, "type") == 0 && i < argc) {
        rc = typeText(argv[i]);
    } else if (strcmp(cmd, "move") == 0 && i + 1 < argc) {
        move(argv[i], argv[i + 1]);
    } else if (strcmp(cmd, "click") == 0 && i + 1 < argc) {
        static const uint32_t buttons[] = {BTN_LEFT, BTN_LEFT, BTN_MIDDLE, BTN_RIGHT};
        int b = i + 2 < argc ? atoi(argv[i + 2]) : 1;
        move(argv[i], argv[i + 1]);
        org_kde_kwin_fake_input_button(fake, buttons[b >= 1 && b <= 3 ? b : 1], 1);
        flushAndWait();
        org_kde_kwin_fake_input_button(fake, buttons[b >= 1 && b <= 3 ? b : 1], 0);
        flushAndWait();
    } else {
        fprintf(stderr, "wl-input: bad command\n");
        rc = 2;
    }
    wl_display_disconnect(display);
    return rc;
}
