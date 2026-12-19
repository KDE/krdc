// Clipboard for X11 (Xlib) or Wayland (ext-data-control-v1), whichever $WAYLAND_DISPLAY selects.
//   clip set <text>   own the clipboard; stays in the background until another owner takes it
//   clip get          print the clipboard as UTF-8 text; exit 1 if it's empty or not text
#include "ext-data-control-v1-client-protocol.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

static const char *text;

// Detach so callers like $(clip set x) don't wait for the owner to exit. Every inherited fd but
// the display connection is closed, or a pipe the caller reads (`krdc-test.sh run | tail`) never ends.
static void daemonize(int keep)
{
    if (fork() > 0) {
        _exit(0);
    }
    setsid();
    int null = open("/dev/null", O_RDWR);
    dup2(null, 0), dup2(null, 1), dup2(null, 2);
    for (int fd = 3; fd < 1024; fd++) {
        if (fd != keep) {
            close(fd);
        }
    }
}

// ---- X11 ----

static int x11(int set)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "clip: can't open X display\n");
        return 1;
    }
    Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, 1, 1, 0, 0, 0);
    Atom clipboard = XInternAtom(dpy, "CLIPBOARD", False), utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    Atom targets = XInternAtom(dpy, "TARGETS", False), prop = XInternAtom(dpy, "CLIP_DATA", False);

    if (!set) {
        XConvertSelection(dpy, clipboard, utf8, prop, win, CurrentTime);
        XFlush(dpy);
        struct pollfd pfd = {ConnectionNumber(dpy), POLLIN, 0};
        for (;;) {
            while (XPending(dpy)) {
                XEvent ev;
                XNextEvent(dpy, &ev);
                if (ev.type != SelectionNotify) {
                    continue;
                }
                if (ev.xselection.property == None) {
                    return 1;
                }
                Atom type;
                int format;
                unsigned long n, rest;
                unsigned char *data;
                XGetWindowProperty(dpy, win, prop, 0, 1 << 24, True, AnyPropertyType, &type, &format, &n, &rest, &data);
                fwrite(data, 1, n, stdout);
                return n == 0;
            }
            if (poll(&pfd, 1, 3000) <= 0) {
                return 1;
            }
        }
    }

    XSetSelectionOwner(dpy, clipboard, win, CurrentTime);
    if (XGetSelectionOwner(dpy, clipboard) != win) {
        fprintf(stderr, "clip: couldn't take the clipboard\n");
        return 1;
    }
    XSync(dpy, False);
    daemonize(ConnectionNumber(dpy));
    for (;;) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == SelectionClear) {
            return 0;
        }
        if (ev.type != SelectionRequest) {
            continue;
        }
        XSelectionRequestEvent *req = &ev.xselectionrequest;
        XSelectionEvent reply = {SelectionNotify, 0, True, req->display, req->requestor, req->selection, req->target, None, req->time};
        if (req->target == targets) {
            Atom list[] = {targets, utf8, XA_STRING};
            XChangeProperty(dpy, req->requestor, req->property, XA_ATOM, 32, PropModeReplace, (unsigned char *)list, 3);
            reply.property = req->property;
        } else if (req->target == utf8 || req->target == XA_STRING) {
            XChangeProperty(dpy, req->requestor, req->property, req->target, 8, PropModeReplace, (const unsigned char *)text, strlen(text));
            reply.property = req->property;
        }
        XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&reply);
        XFlush(dpy);
    }
}

// ---- Wayland ----

#define MIME "text/plain;charset=utf-8"

static struct wl_seat *seat;
static struct ext_data_control_manager_v1 *manager;
static struct ext_data_control_offer_v1 *selection;
static int offerHasText, done;

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    (void)data, (void)version;
    if (strcmp(interface, wl_seat_interface.name) == 0 && !seat) {
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    } else if (strcmp(interface, ext_data_control_manager_v1_interface.name) == 0) {
        manager = wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1);
    }
}
static void global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data, (void)registry, (void)name;
}
static const struct wl_registry_listener registryListener = {global, global_remove};

static void offerMime(void *data, struct ext_data_control_offer_v1 *offer, const char *mime)
{
    (void)data, (void)offer;
    if (strcmp(mime, MIME) == 0) {
        offerHasText = 1;
    }
}
static const struct ext_data_control_offer_v1_listener offerListener = {offerMime};

static void deviceOffer(void *data, struct ext_data_control_device_v1 *device, struct ext_data_control_offer_v1 *offer)
{
    (void)data, (void)device;
    offerHasText = 0;
    ext_data_control_offer_v1_add_listener(offer, &offerListener, NULL);
}
static void deviceSelection(void *data, struct ext_data_control_device_v1 *device, struct ext_data_control_offer_v1 *offer)
{
    (void)data, (void)device;
    selection = offer;
}
static void deviceFinished(void *data, struct ext_data_control_device_v1 *device)
{
    (void)data, (void)device;
    done = 1;
}
static void devicePrimary(void *data, struct ext_data_control_device_v1 *device, struct ext_data_control_offer_v1 *offer)
{
    (void)data, (void)device, (void)offer;
}
static const struct ext_data_control_device_v1_listener deviceListener = {deviceOffer, deviceSelection, deviceFinished, devicePrimary};

static void sourceSend(void *data, struct ext_data_control_source_v1 *source, const char *mime, int32_t fd)
{
    (void)data, (void)source, (void)mime;
    if (write(fd, text, strlen(text)) < 0) {
        perror("clip: write");
    }
    close(fd);
}
static void sourceCancelled(void *data, struct ext_data_control_source_v1 *source)
{
    (void)data, (void)source;
    done = 1;
}
static const struct ext_data_control_source_v1_listener sourceListener = {sourceSend, sourceCancelled};

static int wayland(int set)
{
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "clip: no Wayland display\n");
        return 1;
    }
    wl_registry_add_listener(wl_display_get_registry(display), &registryListener, NULL);
    wl_display_roundtrip(display);
    if (!seat || !manager) {
        fprintf(stderr, "clip: compositor lacks ext_data_control_manager_v1\n");
        return 1;
    }
    struct ext_data_control_device_v1 *device = ext_data_control_manager_v1_get_data_device(manager, seat);
    ext_data_control_device_v1_add_listener(device, &deviceListener, NULL);

    if (set) {
        struct ext_data_control_source_v1 *source = ext_data_control_manager_v1_create_data_source(manager);
        ext_data_control_source_v1_add_listener(source, &sourceListener, NULL);
        ext_data_control_source_v1_offer(source, MIME);
        ext_data_control_source_v1_offer(source, "text/plain");
        ext_data_control_source_v1_offer(source, "UTF8_STRING");
        ext_data_control_device_v1_set_selection(device, source);
        wl_display_roundtrip(display);
        daemonize(wl_display_get_fd(display));
        while (!done && wl_display_dispatch(display) != -1) { }
        return 0;
    }

    wl_display_roundtrip(display);
    if (!selection || !offerHasText) {
        return 1;
    }
    int fds[2];
    if (pipe(fds) < 0) {
        return 1;
    }
    ext_data_control_offer_v1_receive(selection, MIME, fds[1]);
    wl_display_flush(display);
    close(fds[1]);
    char buf[4096];
    ssize_t n, total = 0;
    while ((n = read(fds[0], buf, sizeof buf)) > 0) {
        fwrite(buf, 1, n, stdout);
        total += n;
    }
    return total == 0;
}

int main(int argc, char **argv)
{
    int set = argc == 3 && strcmp(argv[1], "set") == 0;
    if (!set && !(argc == 2 && strcmp(argv[1], "get") == 0)) {
        fprintf(stderr, "usage: clip set <text> | clip get\n");
        return 2;
    }
    text = set ? argv[2] : NULL;
    return getenv("WAYLAND_DISPLAY") ? wayland(set) : x11(set);
}
