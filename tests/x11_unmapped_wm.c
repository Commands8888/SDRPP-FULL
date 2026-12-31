#include <X11/Xlib.h>

#include <signal.h>
#include <stdio.h>
#include <unistd.h>

static volatile sig_atomic_t stopping = 0;
static int x11_error = 0;

static int record_x11_error(Display* display, XErrorEvent* event) {
    (void)display;
    x11_error = event->error_code;
    return 0;
}

static void stop_handler(int signal_number) {
    (void)signal_number;
    stopping = 1;
}

int main(void) {
    Display* display = XOpenDisplay(NULL);
    if (!display) {
        fputs("ERROR: could not open the X11 display\n", stderr);
        return 1;
    }

    XSetErrorHandler(record_x11_error);
    XSelectInput(display, DefaultRootWindow(display), SubstructureRedirectMask);
    XSync(display, False);
    if (x11_error) {
        fprintf(stderr, "ERROR: could not claim X11 SubstructureRedirect (code %d)\n", x11_error);
        XCloseDisplay(display);
        return 1;
    }

    signal(SIGTERM, stop_handler);
    signal(SIGINT, stop_handler);
    puts("READY");
    fflush(stdout);

    // Deliberately do not read or answer MapRequest events. This reproduces
    // the GLFW 3.5.1 waitForVisibilityNotify() timeout spin deterministically.
    while (!stopping) {
        pause();
    }

    XCloseDisplay(display);
    return 0;
}
