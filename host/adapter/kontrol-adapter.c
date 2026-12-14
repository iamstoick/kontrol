/* kontrol-adapter: X11 capture/inject bridge for Kontrol.
 *
 * The pure-Toto core never touches OS APIs. This small host daemon
 * does: it polls the local pointer, buttons and keymap, emits
 * adapter frames (see PROTOCOL.md) over loopback TCP, and replays
 * incoming frames through XTEST.
 *
 * Captured here: pointer motion, buttons 1-3 (held state sampled
 * every 20 ms; very short clicks can be missed), key down/up by raw
 * keycode plus a Barrier modifier mask. Wheel capture is NOT
 * implemented in poll mode (wheel bits are momentary; that needs
 * XInput2 events) — wheel *injection* works.
 *
 * Build (Debian/Ubuntu needs libxtst-dev):
 *   gcc -O2 -Wall -o kontrol-adapter kontrol-adapter.c -lXtst -lX11
 * Run:
 *   ./kontrol-adapter [--port 24801] [--display :0] [--once]
 * Self-test without X (framing round-trip only):
 *   ./kontrol-adapter --selftest [port]
 */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

#define AD_PORT 24801
#define AD_MAXFRAME (1024 * 1024)

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int read_exact(int fd, uint8_t *buf, uint32_t n)
{
    uint32_t off = 0;
    while (off < n) {
        ssize_t r = read(fd, buf + off, n - off);
        if (r == 0) {
            return -1;
        }
        if (r < 0) {
            if (errno == EINTR && !g_stop) {
                continue;
            }
            return -1;
        }
        off += (uint32_t)r;
    }
    return 0;
}

static int write_all(int fd, const uint8_t *buf, uint32_t n)
{
    uint32_t off = 0;
    while (off < n) {
        ssize_t r = write(fd, buf + off, n - off);
        if (r <= 0) {
            if (r < 0 && errno == EINTR && !g_stop) {
                continue;
            }
            return -1;
        }
        off += (uint32_t)r;
    }
    return 0;
}

static int send_frame(int fd, uint8_t kind, const uint8_t *body, uint32_t n)
{
    uint8_t head[5];
    head[0] = (uint8_t)((n + 1) >> 24);
    head[1] = (uint8_t)(((n + 1) >> 16) & 0xff);
    head[2] = (uint8_t)(((n + 1) >> 8) & 0xff);
    head[3] = (uint8_t)((n + 1) & 0xff);
    head[4] = kind;
    if (write_all(fd, head, 5) != 0) {
        return -1;
    }
    if (n > 0 && write_all(fd, body, n) != 0) {
        return -1;
    }
    return 0;
}

static int send_hello(int fd)
{
    uint8_t body[4] = { 0, 0, 0, 1 };
    return send_frame(fd, 'H', body, 4);
}

/* X pointer-button state bits to Barrier modifier mask bits. */
static uint16_t xmask_to_barrier(unsigned int xmask)
{
    uint16_t m = 0;
    if (xmask & ShiftMask) {
        m |= 0x0001;
    }
    if (xmask & ControlMask) {
        m |= 0x0002;
    }
    if (xmask & Mod1Mask) {
        m |= 0x0004;
    }
    if (xmask & Mod4Mask) {
        m |= 0x0010;
    }
    if (xmask & LockMask) {
        m |= 0x1000;
    }
    return m;
}

static int inject_frame(Display *dpy, int screen, uint8_t kind,
                        const uint8_t *b, uint32_t n)
{
    if (kind == 'M' && n == 4) {
        int x = (b[0] << 8) | b[1];
        int y = (b[2] << 8) | b[3];
        XTestFakeMotionEvent(dpy, screen, x, y, CurrentTime);
    } else if (kind == 'R' && n == 4) {
        int dx = (int16_t)((b[0] << 8) | b[1]);
        int dy = (int16_t)((b[2] << 8) | b[3]);
        XTestFakeRelativeMotionEvent(dpy, dx, dy, CurrentTime);
    } else if (kind == 'B' && n == 2) {
        XTestFakeButtonEvent(dpy, b[0], b[1] ? True : False, CurrentTime);
    } else if (kind == 'K' && n == 5) {
        unsigned int code = ((unsigned int)b[0] << 8) | b[1];
        XTestFakeKeyEvent(dpy, code, b[4] ? True : False, CurrentTime);
    } else if (kind == 'W' && n == 4) {
        int dx = (int16_t)((b[0] << 8) | b[1]);
        int dy = (int16_t)((b[2] << 8) | b[3]);
        int btn = 0;
        int ticks = 0;
        if (dx != 0) {
            btn = dx > 0 ? 7 : 6;
            ticks = (abs(dx) + 119) / 120;
        } else if (dy != 0) {
            btn = dy > 0 ? 4 : 5;
            ticks = (abs(dy) + 119) / 120;
        }
        for (int i = 0; i < ticks; i++) {
            XTestFakeButtonEvent(dpy, (unsigned int)btn, True, CurrentTime);
            XTestFakeButtonEvent(dpy, (unsigned int)btn, False, CurrentTime);
        }
    } else {
        return -1;
    }
    XFlush(dpy);
    return 0;
}

static int listen_loopback(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Framing self-test: accept one client, dump one frame as hex,
 * answer the v1 hello, exit. No X needed. */
static int selftest(uint16_t port)
{
    int srv = listen_loopback(port);
    if (srv < 0) {
        fprintf(stderr, "E: bind 127.0.0.1:%u failed: %s\n",
                port, strerror(errno));
        return 1;
    }
    printf("selftest: listening on 127.0.0.1:%u\n", port);
    fflush(stdout);
    int fd = accept(srv, NULL, NULL);
    if (fd < 0) {
        fprintf(stderr, "E: accept failed: %s\n", strerror(errno));
        close(srv);
        return 1;
    }
    uint8_t lenb[4];
    if (read_exact(fd, lenb, 4) != 0) {
        fprintf(stderr, "E: short length\n");
        close(fd);
        close(srv);
        return 1;
    }
    uint32_t n = ((uint32_t)lenb[0] << 24) | ((uint32_t)lenb[1] << 16) |
                 ((uint32_t)lenb[2] << 8) | lenb[3];
    if (n < 1 || n > AD_MAXFRAME) {
        fprintf(stderr, "E: bad length %u\n", n);
        close(fd);
        close(srv);
        return 1;
    }
    uint8_t *body = malloc(n);
    if (!body) {
        close(fd);
        close(srv);
        return 1;
    }
    if (read_exact(fd, body, n) != 0) {
        fprintf(stderr, "E: short body\n");
        free(body);
        close(fd);
        close(srv);
        return 1;
    }
    printf("frame kind=%c len=%u data=", body[0], n);
    for (uint32_t i = 1; i < n; i++) {
        printf("%02x", body[i]);
    }
    printf("\n");
    free(body);
    if (send_hello(fd) != 0) {
        fprintf(stderr, "E: hello send failed\n");
        close(fd);
        close(srv);
        return 1;
    }
    printf("selftest: ok\n");
    close(fd);
    close(srv);
    return 0;
}

static int serve_once(Display *dpy, int screen, Window root, int fd)
{
    if (send_hello(fd) != 0) {
        return -1;
    }
    int prev_x = -1, prev_y = -1;
    unsigned int prev_btn = 0;
    uint8_t prev_keys[32];
    memset(prev_keys, 0, sizeof(prev_keys));
    uint8_t frame[AD_MAXFRAME];

    while (!g_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { 0, 20000 };
        int r = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (r > 0) {
            uint8_t lenb[4];
            if (read_exact(fd, lenb, 4) != 0) {
                return 0;
            }
            uint32_t n = ((uint32_t)lenb[0] << 24) |
                         ((uint32_t)lenb[1] << 16) |
                         ((uint32_t)lenb[2] << 8) | lenb[3];
            if (n < 1 || n > AD_MAXFRAME) {
                return -1;
            }
            if (read_exact(fd, frame, n) != 0) {
                return 0;
            }
            if (inject_frame(dpy, screen, frame[0], frame + 1, n - 1) != 0) {
                /* tell Toto the frame was rejected; keep serving */
                static const uint8_t msg[] = "bad inject frame";
                uint8_t eb[4 + sizeof(msg) - 1];
                eb[0] = 0;
                eb[1] = 0;
                eb[2] = 0;
                eb[3] = (uint8_t)(sizeof(msg) - 1);
                memcpy(eb + 4, msg, sizeof(msg) - 1);
                if (send_frame(fd, 'E', eb, sizeof(eb)) != 0) {
                    return -1;
                }
            }
        }
        /* capture poll */
        Window rret, cret;
        int rx, ry, wx, wy;
        unsigned int mask;
        if (!XQueryPointer(dpy, root, &rret, &cret, &rx, &ry,
                           &wx, &wy, &mask)) {
            continue;
        }
        if (rx != prev_x || ry != prev_y) {
            prev_x = rx;
            prev_y = ry;
            uint8_t b[4] = { (uint8_t)(rx >> 8), (uint8_t)rx,
                             (uint8_t)(ry >> 8), (uint8_t)ry };
            if (send_frame(fd, 'M', b, 4) != 0) {
                return -1;
            }
        }
        unsigned int btn = mask & (Button1Mask | Button2Mask | Button3Mask);
        unsigned int changed = btn ^ prev_btn;
        unsigned int bits[3] = { Button1Mask, Button2Mask, Button3Mask };
        for (int i = 0; i < 3; i++) {
            if (changed & bits[i]) {
                uint8_t b[2] = { (uint8_t)(i + 1),
                                 (btn & bits[i]) ? 1 : 0 };
                if (send_frame(fd, 'B', b, 2) != 0) {
                    return -1;
                }
            }
        }
        prev_btn = btn;
        uint8_t keys[32];
        XQueryKeymap(dpy, (char *)keys);
        uint16_t bmask = xmask_to_barrier(mask);
        for (int i = 0; i < 32; i++) {
            uint8_t diff = keys[i] ^ prev_keys[i];
            for (int j = 0; j < 8; j++) {
                if (diff & (1u << j)) {
                    unsigned int code = (unsigned int)(i * 8 + j);
                    uint8_t b[5] = { (uint8_t)(code >> 8),
                                     (uint8_t)code,
                                     (uint8_t)(bmask >> 8),
                                     (uint8_t)bmask,
                                     (keys[i] & (1u << j)) ? 1 : 0 };
                    if (send_frame(fd, 'K', b, 5) != 0) {
                        return -1;
                    }
                }
            }
        }
        memcpy(prev_keys, keys, sizeof(prev_keys));
    }
    return 0;
}

int main(int argc, char **argv)
{
    uint16_t port = AD_PORT;
    const char *display = NULL;
    int once = 0;
    int do_selftest = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--display") == 0 && i + 1 < argc) {
            display = argv[++i];
        } else if (strcmp(argv[i], "--once") == 0) {
            once = 1;
        } else if (strcmp(argv[i], "--selftest") == 0) {
            do_selftest = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                port = (uint16_t)atoi(argv[++i]);
            }
        } else {
            fprintf(stderr, "usage: %s [--port N] [--display D] [--once] [--selftest [port]]\n",
                    argv[0]);
            return 2;
        }
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    if (do_selftest) {
        return selftest(port);
    }
    Display *dpy = XOpenDisplay(display);
    if (!dpy) {
        fprintf(stderr, "E: cannot open display '%s'\n",
                display ? display : "(default)");
        return 2;
    }
    int dummy, major, minor;
    Bool has_xtest = XTestQueryExtension(dpy, &dummy, &dummy, &major, &minor);
    if (!has_xtest) {
        fprintf(stderr, "E: XTEST extension missing\n");
        XCloseDisplay(dpy);
        return 2;
    }
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);

    int srv = listen_loopback(port);
    if (srv < 0) {
        fprintf(stderr, "E: bind 127.0.0.1:%u failed: %s\n",
                port, strerror(errno));
        XCloseDisplay(dpy);
        return 1;
    }
    printf("kontrol-adapter: display %s, listening on 127.0.0.1:%u\n",
           DisplayString(dpy), port);
    fflush(stdout);

    int rc = 0;
    while (!g_stop) {
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "E: accept failed: %s\n", strerror(errno));
            rc = 1;
            break;
        }
        if (serve_once(dpy, screen, root, fd) != 0) {
            fprintf(stderr, "W: client session ended with error\n");
        }
        close(fd);
        if (once) {
            break;
        }
    }
    close(srv);
    XCloseDisplay(dpy);
    return rc;
}
