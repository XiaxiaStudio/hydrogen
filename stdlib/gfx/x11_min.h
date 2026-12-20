/* Minimal X11 prototypes for the Hydrogen gfx X11 backend (x11.hydro).
 *
 * The X11 development headers are not required: Hydrogen's FFI scanner reads
 * this file to validate prototypes.  All pointer parameters are written as
 * `void *` so that H can pass Int handles (see docs/FFI_DESIGN.md).
 *
 * Note: Hydrogen's C FFI currently supports at most 8 integer/pointer
 * arguments per C call.  XCreateSimpleWindow actually takes 9 arguments; the
 * prototype below omits the trailing `unsigned long background` argument.  The
 * 8-argument call leaves the initial background pixel unspecified (the C ABI
 * reads it from the stack); the backend repaints the window on every present()
 * call so only the pre-first-paint background color is affected.  A proper fix
 * is extending the FFI to >8 C arguments (tracked in GAME_DEV.md limitations).
 * XCreateImage / XPutImage (10 arguments each) and XCreateWindow (11) are
 * therefore declared here for reference only and are not callable from H yet.
 */

void *XOpenDisplay(void *name);
int XCloseDisplay(void *display);
int XDefaultScreen(void *display);
void *XDefaultVisual(void *display, int screen);
int XDefaultDepth(void *display, int screen);
unsigned long XRootWindow(void *display, int screen);
unsigned long XCreateSimpleWindow(void *display, unsigned long parent, int x, int y, unsigned int width, unsigned int height, unsigned int border_width, unsigned long border);
int XStoreName(void *display, unsigned long window, const char *name);
int XSelectInput(void *display, unsigned long window, long event_mask);
int XMapWindow(void *display, unsigned long window);
void *XCreateGC(void *display, unsigned long drawable, unsigned long mask, void *values);
int XFreeGC(void *display, void *gc);
int XSetForeground(void *display, void *gc, unsigned long pixel);
int XFillRectangle(void *display, unsigned long drawable, void *gc, int x, int y, unsigned int width, unsigned int height);
int XDrawLine(void *display, unsigned long drawable, void *gc, int x1, int y1, int x2, int y2);
int XDrawPoint(void *display, unsigned long drawable, void *gc, int x, int y);
int XSync(void *display, int discard);
int XFlush(void *display);
int XPending(void *display);
int XNextEvent(void *display, void *event);
int XLookupString(void *event, void *buffer, int nbytes, void *keysym, void *status);
unsigned long XInternAtom(void *display, const char *name, int only_if_exists);
int XSetWMProtocols(void *display, unsigned long window, void *protocols, int count);
int XDestroyWindow(void *display, unsigned long window);
int XFree(void *data);

/* Reference-only prototypes (blocked today by the 8-argument C FFI limit):
 *
 * void *XCreateImage(void *display, void *visual, unsigned int depth, int format, int offset, void *data, unsigned int width, unsigned int height, int bitmap_pad, int bytes_per_line);
 * int XPutImage(void *display, unsigned long drawable, void *gc, void *image, int src_x, int src_y, int dest_x, int dest_y, unsigned int width, unsigned int height);
 * int XDestroyImage(void *image);
 * unsigned long XCreateWindow(void *display, unsigned long parent, int x, int y, unsigned int width, unsigned int height, unsigned int border_width, int depth, unsigned int class, void *visual, unsigned long valuemask, void *attributes);
 */
