#ifndef PLATFORM_H
#define PLATFORM_H

#include <cstddef>              // size_t
#include <cstdlib>              // getenv
#include <filesystem>           // path, canonical, temp_directory_path
#include <fstream>              // ifstream (reading captured child stderr)
#include <functional>           // function (spawnWrite producer callback)
#include <sstream>              // ostringstream (child stderr buffer)
#include <string>               // string
#include <vector>               // vector (spawnWrite argv)

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>            // GetModuleFileNameA, SetConsoleOutputCP, CreateProcessA, CreatePipe
#undef FALSE
#undef TRUE
#undef IN
#undef NEAR
#undef FAR
#include <io.h>                 // _isatty, _fileno
#include <process.h>            // _getpid
#include <cstdio>               // _popen, _pclose, fgets
#else
#include <unistd.h>             // isatty, fileno, getpid, pipe, fork, execvp, write, dup2, _exit
#include <cerrno>               // errno, EINTR
#include <csignal>              // signal, SIG_IGN, SIGPIPE (child dying mid-stream)
#include <cstdio>               // popen, pclose, fgets
#include <fcntl.h>              // open, O_WRONLY, O_CREAT, O_TRUNC (child stderr file)
#include <sys/wait.h>           // waitpid, WIFEXITED, WEXITSTATUS
#ifdef __APPLE__
#include <mach-o/dyld.h>        // _NSGetExecutablePath
#endif
#endif

namespace platform {

    inline std::string getHomeDir() {
#ifdef _WIN32
        const char* home = std::getenv("USERPROFILE");
#else
        const char* home = std::getenv("HOME");
#endif
        return home ? std::string(home) : ".";
    }

    inline std::string getExePath() {
        std::filesystem::path exe;
#ifdef _WIN32
        char buf[MAX_PATH];
        DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            exe = std::filesystem::canonical(buf);
        }
#elif defined(__APPLE__)
        char buf[1024];
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) == 0) {
            exe = std::filesystem::canonical(buf);
        }
#elif defined(__linux__)
        exe = std::filesystem::canonical("/proc/self/exe");
#endif
        if (!exe.empty()) return exe.parent_path().string();
        return ".";
    }

    inline bool isInteractiveTTY() {
#ifdef _WIN32
        return _isatty(_fileno(stdin));
#else
        return isatty(fileno(stdin));
#endif
    }

    inline std::string getTempDir() {
        return std::filesystem::temp_directory_path().string();
    }

    inline int getProcessId() {
#ifdef _WIN32
        return _getpid();
#else
        return getpid();
#endif
    }

    inline std::string popenRead(const char* cmd) {
#ifdef _WIN32
        FILE* pipe = _popen(cmd, "r");
#else
        FILE* pipe = popen(cmd, "r");
#endif
        if (!pipe) return "";
        std::string result;
        char buf[4096];
        while (fgets(buf, sizeof(buf), pipe)) {
            result += buf;
        }
#ifdef _WIN32
        int status = _pclose(pipe);
#else
        int status = pclose(pipe);
#endif
        if (status != 0) return "";
        return result;
    }

    // --- Argv-based child process with a writable stdin ---
    //
    // popenRead above hands a single string to /bin/sh; anything built from a
    // user script would be reparsed as shell syntax. spawnWrite passes an
    // argument vector to the OS instead, so paths are never interpreted.
    // Child stderr is captured through a temp file rather than a second pipe:
    // with only one pipe there is no way to deadlock on a full stderr buffer
    // while we are busy streaming frames in.

    // Writes one buffer to the child's stdin; false means the pipe broke.
    using SpawnWriter = std::function<bool(const unsigned char*, std::size_t)>;

    inline std::string spawnStderrPath() {
        return (std::filesystem::path(getTempDir()) /
                ("mac-spawn-" + std::to_string(getProcessId()) + ".err")).string();
    }

    inline std::string drainSpawnStderr(const std::string& path) {
        std::ostringstream ss;
        {
            std::ifstream in(path, std::ios::binary);
            ss << in.rdbuf();
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return ss.str();
    }

#ifdef _WIN32
    // Quote one argument per the MSVCRT / CommandLineToArgvW rules so that
    // CreateProcess reassembles exactly the argv we meant. Windows has no
    // argv-array spawn, so this quoting is the injection boundary.
    inline std::string quoteWindowsArg(const std::string& arg) {
        if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) return arg;
        std::string out = "\"";
        for (std::size_t i = 0; ; i++) {
            std::size_t backslashes = 0;
            while (i < arg.size() && arg[i] == '\\') { backslashes++; i++; }
            if (i == arg.size()) {
                out.append(backslashes * 2, '\\');
                break;
            }
            if (arg[i] == '"') {
                out.append(backslashes * 2 + 1, '\\');
                out += '"';
            } else {
                out.append(backslashes, '\\');
                out += arg[i];
            }
        }
        out += '"';
        return out;
    }

    inline bool spawnWriteRaw(const std::vector<std::string>& argv,
                              const std::function<bool(const SpawnWriter&)>& produce,
                              const std::string& stderrPath) {
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return false;
        // Only the read end is inherited; the child must not hold our writer.
        SetHandleInformation(writeEnd, HANDLE_FLAG_INHERIT, 0);

        HANDLE errHandle = CreateFileA(stderrPath.c_str(), GENERIC_WRITE,
                                       FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);

        std::string cmdline;
        for (auto& arg : argv) {
            if (!cmdline.empty()) cmdline += ' ';
            cmdline += quoteWindowsArg(arg);
        }
        std::vector<char> mutableCmd(cmdline.begin(), cmdline.end());
        mutableCmd.push_back('\0');

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = readEnd;
        si.hStdOutput = errHandle;
        si.hStdError = errHandle;

        PROCESS_INFORMATION pi{};
        BOOL started = CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr,
                                      TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(readEnd);
        if (errHandle != INVALID_HANDLE_VALUE) CloseHandle(errHandle);
        if (!started) {
            CloseHandle(writeEnd);
            return false;
        }

        bool wrote = produce([&](const unsigned char* data, std::size_t len) {
            while (len > 0) {
                DWORD written = 0;
                DWORD chunk = static_cast<DWORD>(len > 1u << 20 ? 1u << 20 : len);
                if (!WriteFile(writeEnd, data, chunk, &written, nullptr) || written == 0) return false;
                data += written;
                len -= written;
            }
            return true;
        });
        CloseHandle(writeEnd);

        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return wrote && code == 0;
    }
#else
    inline bool spawnWriteRaw(const std::vector<std::string>& argv,
                              const std::function<bool(const SpawnWriter&)>& produce,
                              const std::string& stderrPath) {
        int fds[2];
        if (pipe(fds) != 0) return false;

        std::vector<char*> cargv;
        for (auto& arg : argv) cargv.push_back(const_cast<char*>(arg.c_str()));
        cargv.push_back(nullptr);

        pid_t pid = fork();
        if (pid < 0) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }
        if (pid == 0) {
            // Child: stdin from the pipe, stderr to the temp file, stdout muted.
            close(fds[1]);
            dup2(fds[0], STDIN_FILENO);
            close(fds[0]);
            int errFd = open(stderrPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (errFd >= 0) {
                dup2(errFd, STDERR_FILENO);
                dup2(errFd, STDOUT_FILENO);
                close(errFd);
            }
            execvp(cargv[0], cargv.data());
            _exit(127);  // exec failed - 127 matches the shell's convention
        }

        close(fds[0]);
        // Without this a child that dies mid-stream kills us silently.
        auto oldPipe = signal(SIGPIPE, SIG_IGN);
        bool wrote = produce([&](const unsigned char* data, std::size_t len) {
            while (len > 0) {
                ssize_t n = write(fds[1], data, len);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    return false;
                }
                data += n;
                len -= static_cast<std::size_t>(n);
            }
            return true;
        });
        close(fds[1]);
        signal(SIGPIPE, oldPipe);

        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return wrote && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
#endif

    // Spawn argv (no shell), stream bytes into its stdin, capture its stderr.
    // True only when the child started and exited 0.
    inline bool spawnWrite(const std::vector<std::string>& argv,
                           const std::function<bool(const SpawnWriter&)>& produce,
                           std::string& errOut) {
        if (argv.empty()) return false;
        auto errPath = spawnStderrPath();
        bool ok = spawnWriteRaw(argv, produce, errPath);
        errOut = drainSpawnStderr(errPath);
        return ok;
    }

    // Run argv with output discarded; true if it started and exited 0.
    inline bool spawnProbe(const std::vector<std::string>& argv) {
        std::string err;
        return spawnWrite(argv, [](const SpawnWriter&) { return true; }, err);
    }

    inline const char* nullDevice() {
#ifdef _WIN32
        return "2>NUL";
#else
        return "2>/dev/null";
#endif
    }

    inline void enableAnsiEscapes() {
#ifdef _WIN32
        SetConsoleOutputCP(CP_UTF8);
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut != INVALID_HANDLE_VALUE) {
            DWORD mode = 0;
            if (GetConsoleMode(hOut, &mode)) {
                SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
            }
        }
        HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
        if (hErr != INVALID_HANDLE_VALUE) {
            DWORD mode = 0;
            if (GetConsoleMode(hErr, &mode)) {
                SetConsoleMode(hErr, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
            }
        }
#endif
    }

    inline std::string installDir() {
        return getHomeDir() + "/.mac";
    }

    inline std::string historyFile() {
        return getHomeDir() + "/.mac_history";
    }

    inline std::string outputDir() {
        return getHomeDir() + "/mac/output";
    }

#ifdef _WIN32
    inline std::string binLink() {
        return getHomeDir() + "/.mac/mac.exe";
    }
#else
    inline std::string binLink() {
        return getHomeDir() + "/.local/bin/mac";
    }
#endif

} // namespace platform

#endif // PLATFORM_H
