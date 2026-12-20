// Xlib FFI declarations for the X11 window backend (x11.hy).
//
// This module is platform-gated by its ".linux.hy" suffix: the compiler only
// binds its `extern "C"` declarations on Linux targets.  On x86_64-windows
// (or any non-Linux target) they become zero-returning H stubs, so x11.hy and
// the portable gfx backend can be imported without libX11.
//
// Linked with: --include stdlib/gfx/x11_min.h --link X11
// --- Xlib (prototypes in x11_min.h) ----------------------------------------
extern "C" fn XOpenDisplay(name: Int) -> Int;
extern "C" fn XCloseDisplay(display: Int) -> Int;
extern "C" fn XDefaultScreen(display: Int) -> Int;
extern "C" fn XDefaultVisual(display: Int, screen: Int) -> Int;
extern "C" fn XDefaultDepth(display: Int, screen: Int) -> Int;
extern "C" fn XRootWindow(display: Int, screen: Int) -> Int;
extern "C" fn XCreateSimpleWindow(
    display: Int, parent: Int, x: Int, y: Int, w: Int, h: Int, border_width: Int, border: Int,
) -> Int;
extern "C" fn XStoreName(display: Int, window: Int, name: String) -> Int;
extern "C" fn XSelectInput(display: Int, window: Int, mask: Int) -> Int;
extern "C" fn XMapWindow(display: Int, window: Int) -> Int;
extern "C" fn XCreateGC(display: Int, drawable: Int, mask: Int, values: Int) -> Int;
extern "C" fn XFreeGC(display: Int, gc: Int) -> Int;
extern "C" fn XSetForeground(display: Int, gc: Int, pixel: Int) -> Int;
extern "C" fn XFillRectangle(
    display: Int, drawable: Int, gc: Int, x: Int, y: Int, w: Int, h: Int,
) -> Int;
extern "C" fn XDrawLine(
    display: Int, drawable: Int, gc: Int, x1: Int, y1: Int, x2: Int, y2: Int,
) -> Int;
extern "C" fn XDrawPoint(display: Int, drawable: Int, gc: Int, x: Int, y: Int) -> Int;
extern "C" fn XSync(display: Int, discard: Int) -> Int;
extern "C" fn XFlush(display: Int) -> Int;
extern "C" fn XPending(display: Int) -> Int;
extern "C" fn XNextEvent(display: Int, event: Int) -> Int;
extern "C" fn XLookupString(event: Int, buffer: Int, nbytes: Int, keysym: Int, status: Int) -> Int;
extern "C" fn XInternAtom(display: Int, name: String, only_if_exists: Int) -> Int;
extern "C" fn XSetWMProtocols(display: Int, window: Int, protocols: Int, count: Int) -> Int;
extern "C" fn XDestroyWindow(display: Int, window: Int) -> Int;
