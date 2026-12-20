/* Minimal fixed-argument Win32 prototypes for the tests/windows/ffi fixtures.
   The Linux build host has no Windows SDK, so the fixtures declare the exact
   prototypes of the KERNEL32 entry points they call in this small header. */
unsigned int GetCurrentProcessId(void);
unsigned long long GetTickCount64(void);
int MultiByteToWideChar(unsigned int CodePage, unsigned int dwFlags,
                        const char *lpMultiByteStr, int cbMultiByte,
                        void *lpWideCharStr, int cchWideChar);
