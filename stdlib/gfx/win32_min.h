/* Minimal Win32 prototypes for the Hydrogen Windows gfx backend (win32.hydro,
 * winmm.hydro).  No Windows SDK headers are needed: Hydrogen's FFI scanner reads
 * this file on the build host (Linux/ARM64) to validate prototypes and infer
 * argument/return widths (see docs/GAME_DEV.md, "Windows backend").
 *
 * All pointers/handles are written as `void *` (or `const void *`) so H can
 * pass malloc'd addresses / opaque handles as Int; `const char *` is the one
 * string parameter kind and maps to the H String type (UTF-8, copied to a
 * NUL-terminated temporary by the FFI call site).  Wide-string (UTF-16)
 * arguments are passed as Int pointers to buffers built with MultiByteToWideChar.
 *
 * Build/run a Windows gfx program with:
 *   --include stdlib/gfx/win32_min.h --link kernel32 --link user32 \
 *   --link gdi32 --link winmm
 *
 * The functions below are resolved dynamically at startup by the W4 Windows
 * FFI runtime (GetModuleHandleW/LoadLibraryW/GetProcAddress) from the linked
 * DLLs (a missing DLL/symbol panics with the W4 "FFI: ..." message).
 */

/* --- KERNEL32 ------------------------------------------------------------ */
void *GetModuleHandleW(const void *name);
unsigned int GetTickCount(void);
unsigned int GetLastError(void);
int MultiByteToWideChar(unsigned int cp, unsigned int flags, const char *src, int cb, void *dst, int cch);

/* --- USER32 -------------------------------------------------------------- */
unsigned short RegisterClassExW(const void *wc);
int UnregisterClassW(const void *cls, void *inst);
void *CreateWindowExW(unsigned int ex_style, const void *cls, const void *title, unsigned int style, int x, int y, int w, int h, void *parent, void *menu, void *inst, void *param);
int DestroyWindow(void *hwnd);
int ShowWindow(void *hwnd, int cmd);
int UpdateWindow(void *hwnd);
int PeekMessageW(void *msg, void *hwnd, unsigned int min, unsigned int max, unsigned int remove);
int TranslateMessage(const void *msg);
int DispatchMessageW(const void *msg);
int PostMessageW(void *hwnd, unsigned int msg, unsigned long wparam, long long lparam);
long long DefWindowProcW(void *hwnd, unsigned int msg, unsigned long wparam, long long lparam);
void PostQuitMessage(int code);
short GetAsyncKeyState(int vk);
int GetCursorPos(void *pt);
int ScreenToClient(void *hwnd, void *pt);
void *GetDC(void *hwnd);
int ReleaseDC(void *hwnd, void *hdc);
int SetWindowTextW(void *hwnd, const void *text);
int AdjustWindowRectEx(void *rect, unsigned int style, int menu, unsigned int ex_style);
void *LoadCursorW(void *inst, const void *name);
int IsWindow(void *hwnd);

/* --- GDI32 --------------------------------------------------------------- */
void *CreateDIBSection(void *hdc, const void *bmi, unsigned int usage, void *bits, void *section, unsigned int offset);
void *CreateCompatibleDC(void *hdc);
void *SelectObject(void *hdc, void *obj);
int DeleteObject(void *obj);
int DeleteDC(void *hdc);
int BitBlt(void *dst, int x, int y, int w, int h, void *src, int sx, int sy, unsigned int rop);
int StretchDIBits(void *hdc, int x_dst, int y_dst, int w_dst, int h_dst, int x_src, int y_src, int w_src, int h_src, void *bits, const void *bmi, unsigned int usage, unsigned int rop);
void *GetStockObject(int index);

/* --- WINMM --------------------------------------------------------------- */
unsigned int timeBeginPeriod(unsigned int uPeriod);
unsigned int timeEndPeriod(unsigned int uPeriod);
unsigned int waveOutGetNumDevs(void);
unsigned int waveOutOpen(void *phwo, void *device, const void *fmt, void *callback, void *instance, unsigned int flags);
unsigned int waveOutPrepareHeader(void *hwo, void *hdr, unsigned int cb);
unsigned int waveOutWrite(void *hwo, void *hdr, unsigned int cb);
unsigned int waveOutUnprepareHeader(void *hwo, void *hdr, unsigned int cb);
unsigned int waveOutReset(void *hwo);
unsigned int waveOutClose(void *hwo);
