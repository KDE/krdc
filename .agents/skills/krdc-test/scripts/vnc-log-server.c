// Minimal VNC server for KRDC tests. Logs every key, pointer and clipboard
// event the client sends, one per line on stdout:
//   key down 0xffe3            (X keysym)
//   key down 0x61 'a'
//   pointer 120 44 mask 1
//   cuttext "hello"
//   resize 1024x768
// Usage: vnc-log-server [options] [port [control-fifo]]
//   --size WxH          initial framebuffer size (default 800x600)
//   --redraw HZ|max     constantly redraw the framebuffer at HZ fps or max rate (default 0)
//   --password PW       require VNC password authentication
//   --resize WxH[@MS]   resize to WxH (or alternate with initial size every MS ms)
// Control FIFO commands:
//   clip <text>         send <text> to the client's clipboard
//   resize WxH          resize the framebuffer to WxH
//   redraw HZ|max|0     change the constant redraw rate
//   cursor              send a test cursor shape to connected clients

#include <fcntl.h>
#include <rfb/rfb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int lastMask = -1;

static int64_t monotonicNs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int parseSize(const char *arg, int *w, int *h)
{
    int pw = 0, ph = 0;
    if (sscanf(arg, "%dx%d", &pw, &ph) != 2 || pw <= 0 || ph <= 0)
        return 0;
    *w = pw;
    *h = ph;
    return 1;
}

static void fillStaticFrame(char *fb, int w, int h)
{
    for (int i = 0; i < w * h * 4; i += 4) {
        fb[i] = 40;
        fb[i + 1] = 90;
        fb[i + 2] = 160;
        fb[i + 3] = 0;
    }
}

// Fast deterministic moving band/grid pattern: realistic for tight/zlib/hextile
// without turning into incompressible noise.
static void fillAnimatedFrame(char *fb, int w, int h, unsigned int frame)
{
    uint32_t *px = (uint32_t *)fb;
    const int bandH = 32;
    const int shiftY = (int)((frame * 13U) % (unsigned int)h);
    const int barX = (int)((frame * 29U) % (unsigned int)w);
    const int barW = w / 8 > 32 ? w / 8 : 32;

    for (int y = 0; y < h; ++y) {
        uint32_t *row = px + (size_t)y * (size_t)w;
        const int by = ((y + shiftY) / bandH) & 7;
        const uint8_t r0 = (uint8_t)(40 + by * 24);
        const uint8_t g0 = (uint8_t)(60 + ((by + (int)(frame & 7U)) & 7) * 20);
        const uint8_t b0 = (uint8_t)(100 + ((y * 120) / h));
        const uint32_t base = (uint32_t)r0 | ((uint32_t)g0 << 8) | ((uint32_t)b0 << 16);
        const uint32_t alt = (uint32_t)(r0 ^ 0x40) | ((uint32_t)(g0 ^ 0x30) << 8) | ((uint32_t)(b0 ^ 0x50) << 16);

        // Fill in 64-pixel horizontal tiles so encoders see structured content.
        for (int x = 0; x < w;) {
            const int end = x + 64 < w ? x + 64 : w;
            const uint32_t color = (((x >> 6) + by) & 1) ? alt : base;
            for (; x < end; ++x)
                row[x] = color;
        }
        // Moving vertical bar across the frame.
        const uint32_t barColor = (uint32_t)(220) | ((uint32_t)(180 - (by * 16)) << 8) | ((uint32_t)(40 + (frame & 63U) * 2) << 16);
        for (int i = 0; i < barW; ++i) {
            const int x = (barX + i) % w;
            row[x] = barColor;
        }
    }
}

static void resizeServer(rfbScreenInfoPtr s, int newW, int newH, int animated, unsigned int frame)
{
    if (newW <= 0 || newH <= 0 || (newW == s->width && newH == s->height))
        return;
    char *newFb = calloc((size_t)newW * (size_t)newH, 4);
    if (!newFb)
        return;
    if (animated)
        fillAnimatedFrame(newFb, newW, newH, frame);
    else
        fillStaticFrame(newFb, newW, newH);
    char *oldFb = s->frameBuffer;
    rfbNewFramebuffer(s, newFb, newW, newH, 8, 3, 4);
    free(oldFb);
    rfbMarkRectAsModified(s, 0, 0, newW, newH);
    printf("resize %dx%d\n", newW, newH);
    fflush(stdout);
}

static void sendTestCursor(rfbScreenInfoPtr s)
{
    static const char *shape =
        "X       "
        "XX      "
        "X.X     "
        "X..X    "
        "X...X   "
        "X..X    "
        "X.X     "
        "XX      ";
    static const char *mask =
        "X       "
        "XX      "
        "XXX     "
        "XXXX    "
        "XXXXX   "
        "XXXX    "
        "XXX     "
        "XX      ";
    rfbCursorPtr c = rfbMakeXCursor(8, 8, (char *)shape, (char *)mask);
    if (c) {
        c->xhot = 1;
        c->yhot = 1;
        rfbMakeRichCursorFromXCursor(s, c);
        rfbSetCursor(s, c);
        printf("cursor sent\n");
        fflush(stdout);
    }
}

static void onKey(rfbBool down, rfbKeySym k, rfbClientPtr cl)
{
    (void)cl;
    printf("key %s 0x%lx", down ? "down" : "up", (unsigned long)k);
    if (k >= 0x20 && k < 0x7f)
        printf(" '%c'", (char)k);
    printf("\n");
    fflush(stdout);
}

static void onPointer(int mask, int x, int y, rfbClientPtr cl)
{
    // Motion floods the log; only report button changes and the position they happened at.
    if (mask != lastMask) {
        printf("pointer %d %d mask %d\n", x, y, mask);
        fflush(stdout);
        lastMask = mask;
    }
    rfbDefaultPtrAddEvent(mask, x, y, cl);
}

static enum rfbNewClientAction onClient(rfbClientPtr cl)
{
    (void)cl;
    printf("client connected\n");
    fflush(stdout);
    return RFB_CLIENT_ACCEPT;
}

static void onCutText(char *str, int len, rfbClientPtr cl)
{
    (void)cl;
    printf("cuttext \"%.*s\"\n", len, str);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int initW = 800, initH = 600;
    int port = 5902;
    const char *ctlPath = NULL;
    char *password = NULL;
    int redrawHz = 0; // 0 = off, >0 = target Hz, -1 = max
    int resizeW = 0, resizeH = 0, resizeMs = 0;
    int posArg = 0;

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--size") == 0 || strcmp(argv[i], "-s") == 0) && i + 1 < argc) {
            if (!parseSize(argv[++i], &initW, &initH)) {
                fprintf(stderr, "invalid --size: %s\n", argv[i]);
                return 1;
            }
        } else if ((strcmp(argv[i], "--redraw") == 0 || strcmp(argv[i], "-r") == 0) && i + 1 < argc) {
            const char *val = argv[++i];
            if (strcmp(val, "max") == 0)
                redrawHz = -1;
            else
                redrawHz = atoi(val);
        } else if ((strcmp(argv[i], "--password") == 0 || strcmp(argv[i], "-p") == 0) && i + 1 < argc) {
            password = argv[++i];
        } else if ((strcmp(argv[i], "--resize") == 0 || strcmp(argv[i], "-R") == 0) && i + 1 < argc) {
            const char *val = argv[++i];
            const char *at = strchr(val, '@');
            if (at) {
                char buf[64];
                size_t len = (size_t)(at - val);
                if (len >= sizeof buf)
                    len = sizeof buf - 1;
                memcpy(buf, val, len);
                buf[len] = '\0';
                if (!parseSize(buf, &resizeW, &resizeH) || (resizeMs = atoi(at + 1)) <= 0) {
                    fprintf(stderr, "invalid --resize: %s\n", val);
                    return 1;
                }
            } else if (!parseSize(val, &resizeW, &resizeH)) {
                fprintf(stderr, "invalid --resize: %s\n", val);
                return 1;
            }
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 1;
        } else if (posArg == 0) {
            port = atoi(argv[i]);
            posArg++;
        } else if (posArg == 1) {
            ctlPath = argv[i];
            posArg++;
        }
    }

    int fakeArgc = 1;
    rfbLogEnable(FALSE);
    rfbScreenInfoPtr s = rfbGetScreen(&fakeArgc, argv, initW, initH, 8, 3, 4);
    s->frameBuffer = calloc((size_t)initW * (size_t)initH, 4);
    if (redrawHz != 0)
        fillAnimatedFrame(s->frameBuffer, initW, initH, 0);
    else
        fillStaticFrame(s->frameBuffer, initW, initH);

    char *passwordList[2] = {password, NULL};
    if (password) {
        s->authPasswdData = passwordList;
        s->passwordCheck = rfbCheckPasswordByList;
    }

    s->kbdAddEvent = onKey;
    s->ptrAddEvent = onPointer;
    s->setXCutText = onCutText;
    s->newClientHook = onClient;
    s->port = port;
    s->ipv6port = 0;
    s->listenInterface = htonl(INADDR_LOOPBACK);
    s->alwaysShared = TRUE;
    rfbInitServer(s);
    if (s->listenSock < 0) {
        fprintf(stderr, "can't listen on port %d\n", port);
        return 1;
    }
    printf("listening %d\n", port);
    fflush(stdout);

    // O_RDWR keeps the FIFO open, so it never reports EOF when a writer goes away.
    FILE *ctl = ctlPath ? fdopen(open(ctlPath, O_RDWR | O_NONBLOCK), "r") : NULL;
    char line[4096];
    unsigned int frame = 0;
    int64_t nextRedrawNs = monotonicNs();
    int64_t nextResizeNs = 0;
    int resizedToAlt = 0;
    int didOneShotResize = 0;

    while (rfbIsActive(s)) {
        long waitUs = 20000;
        const int hasClient = s->clientHead != NULL;
        const int64_t now = monotonicNs();

        if (hasClient && redrawHz != 0) {
            if (redrawHz < 0) {
                waitUs = 1000;
            } else {
                const int64_t remUs = (nextRedrawNs - now) / 1000;
                waitUs = remUs > 0 ? (remUs < 20000 ? (long)remUs : 20000) : 0;
            }
        }
        if (hasClient && resizeW > 0 && resizeMs > 0) {
            if (nextResizeNs == 0)
                nextResizeNs = now + (int64_t)resizeMs * 1000000LL;
            const int64_t remUs = (nextResizeNs - now) / 1000;
            if (remUs >= 0 && remUs < waitUs)
                waitUs = (long)remUs;
            else if (remUs < 0)
                waitUs = 0;
        }

        rfbProcessEvents(s, waitUs);

        const int64_t after = monotonicNs();
        if (s->clientHead != NULL) {
            if (redrawHz != 0 && (redrawHz < 0 || after >= nextRedrawNs)) {
                frame++;
                fillAnimatedFrame(s->frameBuffer, s->width, s->height, frame);
                rfbMarkRectAsModified(s, 0, 0, s->width, s->height);
                if (redrawHz > 0) {
                    const int64_t stepNs = 1000000000LL / redrawHz;
                    nextRedrawNs += stepNs;
                    if (nextRedrawNs < after)
                        nextRedrawNs = after + stepNs;
                }
            }
            if (resizeW > 0) {
                if (resizeMs > 0 && after >= nextResizeNs) {
                    resizedToAlt = !resizedToAlt;
                    resizeServer(s, resizedToAlt ? resizeW : initW, resizedToAlt ? resizeH : initH, redrawHz != 0, frame);
                    nextResizeNs = after + (int64_t)resizeMs * 1000000LL;
                } else if (resizeMs == 0 && !didOneShotResize) {
                    didOneShotResize = 1;
                    resizeServer(s, resizeW, resizeH, redrawHz != 0, frame);
                }
            }
        } else {
            nextResizeNs = 0;
        }

        while (ctl && fgets(line, sizeof line, ctl)) {
            line[strcspn(line, "\n")] = 0;
            if (strncmp(line, "clip ", 5) == 0) {
                rfbSendServerCutText(s, line + 5, (int)strlen(line + 5));
            } else if (strncmp(line, "resize ", 7) == 0) {
                int nw = 0, nh = 0;
                if (parseSize(line + 7, &nw, &nh) || sscanf(line + 7, "%d %d", &nw, &nh) == 2)
                    resizeServer(s, nw, nh, redrawHz != 0, frame);
            } else if (strncmp(line, "redraw ", 7) == 0) {
                if (strcmp(line + 7, "max") == 0)
                    redrawHz = -1;
                else
                    redrawHz = atoi(line + 7);
                nextRedrawNs = monotonicNs();
            } else if (strcmp(line, "cursor") == 0) {
                sendTestCursor(s);
            }
        }
        if (ctl)
            clearerr(ctl);
    }
    return 0;
}
