// Win32 FFI declarations for the Hydrogen Windows gfx backend (win32.hy,
// winmm.hy).  Prototypes live in stdlib/gfx/win32_min.h.
//
// Platform-gated by its ".windows.hy" suffix: on non-Windows targets (ARM64
// native, x86_64-linux) the compiler rewrites these `extern "C"` declarations
// into zero-returning H stubs before Sema, so importing the portable gfx
// backend never links user32/gdi32/winmm on Linux.  On x86_64-windows the
// declarations are bound through the W4 FFI runtime (KERNEL32
// GetModuleHandleW/LoadLibraryW + GetProcAddress, Win64 ABI) to the DLLs
// passed with --link kernel32 --link user32 --link gdi32 --link winmm.
//
// Pointers/handles are Int; strings are String (UTF-8 copied to a
// NUL-terminated C string by the call site) or Int pointers to UTF-16 buffers
// built with MultiByteToWideChar.  The raw memory helpers use cptr.hy
// (malloc/free/memset/memcpy/memmove from ucrtbase.dll, the implicit CRT DLL
// of every Windows FFI build).
import "cptr.hy"

// --- KERNEL32 ---------------------------------------------------------------
extern "C" fn GetModuleHandleW(name: Int) -> Int;
extern "C" fn GetTickCount() -> Int;
extern "C" fn GetLastError() -> Int;
extern "C" fn MultiByteToWideChar(
    cp: Int, flags: Int, src: String, cb: Int, dst: Int, cch: Int,
) -> Int;

// --- USER32 -----------------------------------------------------------------
extern "C" fn RegisterClassExW(wc: Int) -> Int;
extern "C" fn UnregisterClassW(cls: Int, inst: Int) -> Int;
extern "C" fn CreateWindowExW(
    ex_style: Int, cls: Int, title: Int, style: Int, x: Int, y: Int, w: Int, h: Int,
    parent: Int, menu: Int, inst: Int, param: Int,
) -> Int;
extern "C" fn DestroyWindow(hwnd: Int) -> Int;
extern "C" fn ShowWindow(hwnd: Int, cmd: Int) -> Int;
extern "C" fn UpdateWindow(hwnd: Int) -> Int;
extern "C" fn PeekMessageW(msg: Int, hwnd: Int, min: Int, max: Int, remove: Int) -> Int;
extern "C" fn TranslateMessage(msg: Int) -> Int;
extern "C" fn DispatchMessageW(msg: Int) -> Int;
extern "C" fn PostMessageW(hwnd: Int, msg: Int, wparam: Int, lparam: Int) -> Int;
extern "C" fn DefWindowProcW(hwnd: Int, msg: Int, wparam: Int, lparam: Int) -> Int;
extern "C" fn PostQuitMessage(code: Int) -> Unit;
extern "C" fn GetAsyncKeyState(vk: Int) -> Int;
extern "C" fn GetCursorPos(pt: Int) -> Int;
extern "C" fn ScreenToClient(hwnd: Int, pt: Int) -> Int;
extern "C" fn GetDC(hwnd: Int) -> Int;
extern "C" fn ReleaseDC(hwnd: Int, hdc: Int) -> Int;
extern "C" fn SetWindowTextW(hwnd: Int, text: Int) -> Int;
extern "C" fn AdjustWindowRectEx(rect: Int, style: Int, menu: Int, ex_style: Int) -> Int;
extern "C" fn LoadCursorW(inst: Int, name: Int) -> Int;

// --- GDI32 ------------------------------------------------------------------
extern "C" fn CreateDIBSection(
    hdc: Int, bmi: Int, usage: Int, bits: Int, section: Int, offset: Int,
) -> Int;
extern "C" fn CreateCompatibleDC(hdc: Int) -> Int;
extern "C" fn SelectObject(hdc: Int, obj: Int) -> Int;
extern "C" fn DeleteObject(obj: Int) -> Int;
extern "C" fn DeleteDC(hdc: Int) -> Int;
extern "C" fn BitBlt(
    dst: Int, x: Int, y: Int, w: Int, h: Int, src: Int, sx: Int, sy: Int, rop: Int,
) -> Int;
extern "C" fn StretchDIBits(
    hdc: Int, x_dst: Int, y_dst: Int, w_dst: Int, h_dst: Int, x_src: Int, y_src: Int,
    w_src: Int, h_src: Int, bits: Int, bmi: Int, usage: Int, rop: Int,
) -> Int;

// --- WINMM ------------------------------------------------------------------
extern "C" fn waveOutGetNumDevs() -> Int;
extern "C" fn waveOutOpen(
    phwo: Int, device: Int, fmt: Int, callback: Int, instance: Int, flags: Int,
) -> Int;
extern "C" fn waveOutPrepareHeader(hwo: Int, hdr: Int, cb: Int) -> Int;
extern "C" fn waveOutWrite(hwo: Int, hdr: Int, cb: Int) -> Int;
extern "C" fn waveOutUnprepareHeader(hwo: Int, hdr: Int, cb: Int) -> Int;
extern "C" fn waveOutReset(hwo: Int) -> Int;
extern "C" fn waveOutClose(hwo: Int) -> Int;

// --- Compiler/runtime-provided symbol (not a DLL export) --------------------
// Returns the address of the native Win64 window-procedure thunk emitted by
// x64_codegen for Windows gfx builds (stdlib/gfx/win32.hy installs it as
// WNDCLASSEXW.lpfnWndProc).  H FFI has no callback support, so the thunk is
// emitted as runtime code (see docs/WINDOWS_BACKEND.md §14).
extern "C" fn h_win_wndproc_addr() -> Int;
