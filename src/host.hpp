#pragma once

// Host-platform helpers for the Hydrogen compiler (NOT for the generated
// runtime).  The compiler itself is normally built for Linux; this header
// adds the Windows-native host support (hydrogen.exe) while keeping the
// POSIX paths unchanged.
//
// Ported pieces:
//   * own executable path (/proc/self/exe vs GetModuleFileNameW)
//   * temp dir / process id
//   * running child processes (fork/exec/waitpid vs CreateProcessW), both
//     inherited-stdio execution (hydrogen run/test) and stdout/stderr capture
//     with an optional timeout (hydrogen tour, hydrogen mcp)
//   * stdio mode: UTF-8 binary output on Windows + UTF-8 console code page
//
// On Windows the executable carries a manifest with activeCodePage=UTF-8
// (resources/hydrogen.exe.manifest); narrow argv/paths are then UTF-8, so the
// compiler can keep using std::string / std::filesystem with UTF-8 text.

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace host {

inline constexpr bool kWindows =
#if defined(_WIN32)
    true;
#else
    false;
#endif

// ---------------------------------------------------------------------------
// Basics
// ---------------------------------------------------------------------------

inline std::string selfExePath() {
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return "";
    buf.resize(n);
    int need = WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(buf.size()),
                                   nullptr, 0, nullptr, nullptr);
    if (need <= 0) return "";
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(buf.size()), out.data(), need,
                        nullptr, nullptr);
    return out;
#else
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) return p.string();
    return "";
#endif
}

inline std::filesystem::path tempDirectory() {
    std::error_code ec;
    auto p = std::filesystem::temp_directory_path(ec);
    if (!ec && !p.empty()) return p;
#if defined(_WIN32)
    const char* t = std::getenv("TEMP");
    if (t && *t) return std::filesystem::path(t);
    const char* w = std::getenv("TMP");
    if (w && *w) return std::filesystem::path(w);
    return std::filesystem::path("C:\\Windows\\Temp");
#else
    return std::filesystem::path("/tmp");
#endif
}

inline long processId() {
#if defined(_WIN32)
    return static_cast<long>(GetCurrentProcessId());
#else
    return static_cast<long>(getpid());
#endif
}

inline char pathListSeparator() {
#if defined(_WIN32)
    return ';';
#else
    return ':';
#endif
}

inline std::vector<std::string> splitPathList(const std::string& value) {
    std::vector<std::string> out;
    char sep = pathListSeparator();
    size_t start = 0;
    while (start <= value.size()) {
        size_t p = value.find(sep, start);
        if (p == std::string::npos) p = value.size();
        if (p > start) out.push_back(value.substr(start, p - start));
        if (p == value.size()) break;
        start = p + 1;
    }
    return out;
}

// Set stdio to byte-exact UTF-8 and (for an interactive Windows console)
// switch the console code page to UTF-8 so help/diagnostics display correctly.
inline void initStdio() {
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

// ---------------------------------------------------------------------------
// Windows helpers (compiled only on Windows)
// ---------------------------------------------------------------------------

#if defined(_WIN32)

namespace detail {

inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (need <= 0) {
        need = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (need <= 0) return L"";
        std::wstring w(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), need);
        return w;
    }
    std::wstring w(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), need);
    return w;
}

inline std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                   nullptr, nullptr);
    if (need <= 0) return "";
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), need,
                        nullptr, nullptr);
    return out;
}

inline std::string windowsErrorString(DWORD err) {
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string msg;
    if (n && buf) msg = wideToUtf8(std::wstring(buf, n));
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' '))
        msg.pop_back();
    if (msg.empty()) msg = "Windows error " + std::to_string(static_cast<unsigned long>(err));
    return msg;
}

inline void appendQuotedArg(std::wstring& cmd, const std::wstring& arg) {
    if (!cmd.empty()) cmd.push_back(L' ');
    if (arg.empty()) {
        cmd += L"\"\"";
        return;
    }
    bool needQuotes = false;
    for (wchar_t c : arg) {
        if (c == L' ' || c == L'\t' || c == L'"') {
            needQuotes = true;
            break;
        }
    }
    if (!needQuotes) {
        cmd += arg;
        return;
    }
    cmd.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            cmd.append(backslashes * 2 + 1, L'\\');
            cmd.push_back(L'"');
            backslashes = 0;
            continue;
        }
        cmd.append(backslashes, L'\\');
        backslashes = 0;
        cmd.push_back(c);
    }
    cmd.append(backslashes * 2, L'\\');
    cmd.push_back(L'"');
}

inline std::wstring commandLine(const std::filesystem::path& exe,
                               const std::vector<std::string>& args) {
    std::wstring cmd;
    appendQuotedArg(cmd, utf8ToWide(exe.string()));
    for (const auto& a : args) appendQuotedArg(cmd, utf8ToWide(a));
    return cmd;
}

inline void closeHandle(HANDLE& h) {
    if (h != nullptr && h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        h = nullptr;
    }
}

}  // namespace detail

struct CaptureResult {
    int exitCode = 127;
    bool timedOut = false;
    bool spawnFailed = false;
    std::string error;
};

inline int processRun(const std::filesystem::path& exe, const std::vector<std::string>& args,
                      bool replace, std::string& error) {
    (void)replace;  // Windows has no exec(); run the child and propagate its exit code.
    error.clear();
    std::wstring cmd = detail::commandLine(exe, args);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si,
                        &pi)) {
        error = "cannot execute " + exe.string() + ": " +
                detail::windowsErrorString(GetLastError());
        return 127;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    detail::closeHandle(pi.hThread);
    detail::closeHandle(pi.hProcess);
    return static_cast<int>(code);
}

inline CaptureResult captureProcess(const std::filesystem::path& exe,
                                    const std::vector<std::string>& args, std::string& out,
                                    std::string& err, int timeoutMs) {
    CaptureResult r;
    out.clear();
    err.clear();
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE outR = nullptr, outW = nullptr, errR = nullptr, errW = nullptr, nulIn = nullptr;
    auto cleanup = [&]() {
        detail::closeHandle(outR);
        detail::closeHandle(outW);
        detail::closeHandle(errR);
        detail::closeHandle(errW);
        detail::closeHandle(nulIn);
    };
    if (!CreatePipe(&outR, &outW, &sa, 0)) {
        r.spawnFailed = true;
        r.error = "cannot create pipe: " + detail::windowsErrorString(GetLastError());
        cleanup();
        return r;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&errR, &errW, &sa, 0)) {
        r.spawnFailed = true;
        r.error = "cannot create pipe: " + detail::windowsErrorString(GetLastError());
        cleanup();
        return r;
    }
    SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);
    nulIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (nulIn == INVALID_HANDLE_VALUE) {
        nulIn = nullptr;
        r.spawnFailed = true;
        r.error = "cannot open NUL: " + detail::windowsErrorString(GetLastError());
        cleanup();
        return r;
    }

    std::wstring cmd = detail::commandLine(exe, args);
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nulIn;
    si.hStdOutput = outW;
    si.hStdError = errW;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si,
                        &pi)) {
        r.spawnFailed = true;
        r.error = "cannot execute " + exe.string() + ": " +
                  detail::windowsErrorString(GetLastError());
        cleanup();
        return r;
    }
    // Parent no longer needs the child ends or the NUL input handle.
    detail::closeHandle(outW);
    detail::closeHandle(errW);
    detail::closeHandle(nulIn);

    auto start = std::chrono::steady_clock::now();
    bool outOpen = true, errOpen = true;
    bool killed = false;
    auto drain = [&](HANDLE h, std::string& dst, bool& open) {
        if (!open) return;
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) {
                DWORD e = GetLastError();
                if (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED ||
                    e == ERROR_INVALID_HANDLE) {
                    open = false;
                }
                return;
            }
            if (avail == 0) return;
            char buf[4096];
            DWORD want = avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf));
            DWORD got = 0;
            if (!ReadFile(h, buf, want, &got, nullptr) || got == 0) {
                open = false;
                return;
            }
            dst.append(buf, static_cast<size_t>(got));
        }
    };
    for (;;) {
        drain(outR, out, outOpen);
        drain(errR, err, errOpen);
        if (!outOpen && !errOpen) break;
        if (timeoutMs > 0 && !killed) {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start)
                          .count();
            if (ms > timeoutMs) {
                TerminateProcess(pi.hProcess, 124);
                r.timedOut = true;
                killed = true;
                break;
            }
        }
        WaitForSingleObject(pi.hProcess, 5);
        Sleep(2);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    detail::closeHandle(pi.hThread);
    detail::closeHandle(pi.hProcess);
    detail::closeHandle(outR);
    detail::closeHandle(errR);
    if (r.timedOut) {
        r.exitCode = 124;
    } else {
        r.exitCode = static_cast<int>(code);
    }
    return r;
}

#else  // POSIX

struct CaptureResult {
    int exitCode = 127;
    bool timedOut = false;
    bool spawnFailed = false;
    std::string error;
};

inline int processRun(const std::filesystem::path& exe, const std::vector<std::string>& args,
                      bool replace, std::string& error) {
    error.clear();
    std::string exeStr = exe.string();
    std::vector<std::string> argvStorage;
    argvStorage.reserve(args.size() + 1);
    argvStorage.push_back(exeStr);
    for (const auto& a : args) argvStorage.push_back(a);
    std::vector<char*> argv;
    argv.reserve(argvStorage.size() + 1);
    for (auto& a : argvStorage) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    std::cout.flush();
    std::cerr.flush();
    if (replace) {
        execvp(exeStr.c_str(), argv.data());
        error = "cannot execute " + exeStr + ": " + std::strerror(errno);
        return 127;
    }
    pid_t pid = fork();
    if (pid < 0) {
        error = "fork failed";
        return 127;
    }
    if (pid == 0) {
        execvp(exeStr.c_str(), argv.data());
        // Report the exec error to the already-inherited stderr, then exit 127.
        std::string msg = "hydrogen: cannot execute " + exeStr + ": " + std::strerror(errno) + "\n";
        (void)!write(2, msg.data(), msg.size());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            error = "waitpid failed";
            return 1;
        }
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

inline CaptureResult captureProcess(const std::filesystem::path& exe,
                                    const std::vector<std::string>& args, std::string& out,
                                    std::string& err, int timeoutMs) {
    CaptureResult r;
    out.clear();
    err.clear();
    std::string exeStr = exe.string();
    int op[2], ep[2];
    if (pipe(op) != 0) {
        r.spawnFailed = true;
        r.error = "cannot create pipe: " + std::string(std::strerror(errno));
        return r;
    }
    if (pipe(ep) != 0) {
        r.spawnFailed = true;
        r.error = "cannot create pipe: " + std::string(std::strerror(errno));
        close(op[0]);
        close(op[1]);
        return r;
    }
    std::vector<std::string> argvStorage;
    argvStorage.reserve(args.size() + 1);
    argvStorage.push_back(exeStr);
    for (const auto& a : args) argvStorage.push_back(a);
    std::vector<char*> argv;
    argv.reserve(argvStorage.size() + 1);
    for (auto& a : argvStorage) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        r.spawnFailed = true;
        r.error = "fork failed: " + std::string(std::strerror(errno));
        close(op[0]);
        close(op[1]);
        close(ep[0]);
        close(ep[1]);
        return r;
    }
    if (pid == 0) {
        dup2(op[1], 1);
        dup2(ep[1], 2);
        close(op[0]);
        close(op[1]);
        close(ep[0]);
        close(ep[1]);
        execvp(exeStr.c_str(), argv.data());
        _exit(127);
    }
    close(op[1]);
    close(ep[1]);
    bool outOpen = true, errOpen = true, killed = false;
    auto start = std::chrono::steady_clock::now();
    while (outOpen || errOpen) {
        pollfd fds[2];
        int nfds = 0;
        int oi = -1;
        if (outOpen) {
            oi = nfds;
            fds[nfds++] = {op[0], POLLIN, 0};
        }
        if (errOpen) {
            fds[nfds++] = {ep[0], POLLIN, 0};
        }
        int pr = poll(fds, nfds, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            if (!killed && timeoutMs > 0) {
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - start)
                              .count();
                if (ms > timeoutMs) {
                    kill(pid, SIGKILL);
                    r.timedOut = true;
                    killed = true;
                }
            }
            continue;
        }
        bool gotAny = false;
        for (int i = 0; i < nfds; ++i) {
            if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char buf[4096];
            ssize_t n = read(fds[i].fd, buf, sizeof buf);
            if (n > 0) {
                (i == oi ? out : err).append(buf, static_cast<size_t>(n));
                gotAny = true;
            } else if (n == 0) {
                if (i == oi) {
                    close(op[0]);
                    outOpen = false;
                } else {
                    close(ep[0]);
                    errOpen = false;
                }
            } else if (errno != EINTR) {
                if (i == oi) {
                    close(op[0]);
                    outOpen = false;
                } else {
                    close(ep[0]);
                    errOpen = false;
                }
            }
        }
        (void)gotAny;
    }
    if (outOpen) close(op[0]);
    if (errOpen) close(ep[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (r.timedOut) {
        r.exitCode = 124;
        return r;
    }
    if (WIFEXITED(status))
        r.exitCode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        r.exitCode = 128 + WTERMSIG(status);
    else
        r.exitCode = 1;
    return r;
}

#endif

}  // namespace host
