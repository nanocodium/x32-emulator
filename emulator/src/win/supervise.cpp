#include "win/supervise.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>
#include <mmsystem.h>

namespace x32::win {

namespace {

std::string quote(const std::string& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) return arg;
    std::string out = "\"";
    std::size_t slashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        // Backslashes are literal unless a quote follows them.
        out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');
    return out + '"';
}

} // namespace

void realtime_process() {
    ::timeBeginPeriod(1);
    // Windows 11 ignores that request for processes without a visible window unless told not to.
    struct {
        ULONG version, control, state;
    } throttling{1, 0x1 | 0x4, 0}; // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION: both off
    using SetInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    if (HMODULE k = ::GetModuleHandleA("kernel32.dll")) {
        if (auto fn = reinterpret_cast<SetInfo>(reinterpret_cast<void*>(::GetProcAddress(k, "SetProcessInformation"))))
            fn(::GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &throttling, sizeof(throttling));
    }
}

int supervise(int argc, char** argv) {
    DWORD parent_pid = 0;
    int at = 2;
    for (; at < argc && std::strcmp(argv[at], "--") != 0; ++at)
        if (std::strcmp(argv[at], "--parent") == 0 && at + 1 < argc) parent_pid = std::strtoul(argv[++at], nullptr, 10);
    if (++at >= argc) {
        std::fprintf(stderr, "supervise: no program given\n");
        return 2;
    }
    std::string cmd;
    for (int i = at; i < argc; ++i) {
        if (i > at) cmd += ' ';
        cmd += quote(argv[i]);
    }

    HANDLE parent = nullptr;
    if (parent_pid) {
        parent = ::OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
        if (!parent) {
            std::fprintf(stderr, "supervise: the game (process %lu) is gone\n", parent_pid);
            return 3;
        }
    }
    // Every process in the job ends when its last handle closes, so also when this process is killed.
    HANDLE job = ::CreateJobObjectA(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)))
        std::fprintf(stderr, "supervise: no job object (error %lu)\n", ::GetLastError());

    // Inherited: a crash ends the program, which the mod notices, instead of waiting behind a message box.
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<char> line(cmd.begin(), cmd.end());
    line.push_back('\0');
    if (!::CreateProcessA(argv[at], line.data(), nullptr, nullptr, TRUE,
                          CREATE_SUSPENDED | CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "supervise: cannot start %s (error %lu)\n", argv[at], ::GetLastError());
        return 4;
    }
    if (job && !::AssignProcessToJobObject(job, pi.hProcess))
        std::fprintf(stderr, "supervise: cannot put the program in a job (error %lu)\n", ::GetLastError());
    ::ResumeThread(pi.hThread);
    ::CloseHandle(pi.hThread);

    HANDLE waits[2] = {pi.hProcess, parent};
    const DWORD hit = ::WaitForMultipleObjects(parent ? 2 : 1, waits, FALSE, INFINITE);
    if (hit != WAIT_OBJECT_0) {
        ::TerminateProcess(pi.hProcess, 1);
        return 0;
    }
    DWORD code = 1;
    ::GetExitCodeProcess(pi.hProcess, &code);
    return static_cast<int>(code);
}

} // namespace x32::win
