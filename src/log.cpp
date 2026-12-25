// The renderer's log, proxy.log in the session's folder. A line goes into memory and a thread of its own writes it down: on a
// busy disk one line has taken six seconds, and the thread that draws GRID's pictures must never wait for that.
#include "common.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <locale.h>
#include <mutex>

namespace grid1vr {
namespace {

HANDLE logFile = INVALID_HANDLE_VALUE;
HANDLE logWake = nullptr; // for the thread that writes; nullptr: there is none, whoever logs writes
LARGE_INTEGER logStart{}, logFrequency{};
std::mutex linesLock, fileLock; // the lines in memory; the file. Whoever takes both takes the file first
char waiting[1 << 16];
DWORD waitingLength = 0;

void WriteWaiting() noexcept {
    static char lines[sizeof waiting];
    std::lock_guard file(fileLock); // the next lines wait here for these, so the file keeps their order
    DWORD length = 0, written = 0;
    {
        std::lock_guard lock(linesLock);
        length = waitingLength;
        memcpy(lines, waiting, length);
        waitingLength = 0;
    }
    if(length) WriteFile(logFile, lines, length, &written, nullptr);
}

DWORD WINAPI LogWriter(void*) {
    for(ULONGLONG onDisk = GetTickCount64();;) {
        WaitForSingleObject(logWake, INFINITE);
        WriteWaiting();
        if(GetTickCount64() - onDisk < 5000) continue;
        FlushFileBuffers(logFile); // for a PC that stops altogether
        onDisk = GetTickCount64();
    }
}

bool OpenLog(const Config& config) {
    if(!config.active || !config.logDir[0]) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\proxy.log", config.logDir);
    // GRID ends and starts itself again after some changes to its graphics options. Each copy has a
    // log of its own: the newest is proxy.log, the ones before it proxy-1.log, proxy-2.log...
    for(int n = 1; n < 100 && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; ++n) {
        wchar_t earlier[MAX_PATH]{};
        swprintf_s(earlier, L"%s\\proxy-%d.log", config.logDir, n);
        if(MoveFileExW(path, earlier, 0) || (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)) break;
    }
    logFile = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(logFile == INVALID_HANDLE_VALUE) return false;
    QueryPerformanceFrequency(&logFrequency);
    QueryPerformanceCounter(&logStart);
    logWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE writer = logWake ? CreateThread(nullptr, 0, &LogWriter, nullptr, 0, nullptr) : nullptr;
    if(writer) CloseHandle(writer);
    else if(logWake) { CloseHandle(logWake); logWake = nullptr; }
    return true;
}

} // namespace

void Log(const char* format, ...) noexcept {
    static const bool open = OpenLog(GetConfig());
    if(!open) return;
    char line[4400];
    // A folder's name can have any letters: they are written as UTF-8, which the launcher reads the log as.
    static const _locale_t utf8 = _create_locale(LC_CTYPE, ".UTF-8");
    va_list args;
    va_start(args, format);
    _vsnprintf_s_l(line, sizeof line - 2, _TRUNCATE, format, utf8, args); // a line that is too long is cut
    va_end(args);
    if(!*line) strncpy_s(line, sizeof line - 2, format, _TRUNCATE); // a letter that cannot be written
    DWORD length = DWORD(strlen(line));
    line[length++] = '\r';
    line[length++] = '\n';
    for(;;) {
        {
            std::lock_guard lock(linesLock);
            char when[48];
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now); // in here, so that the lines' times are in order too
            const DWORD head = DWORD(sprintf_s(when, "%9.3f [%5lu] ", double(now.QuadPart - logStart.QuadPart) / double(logFrequency.QuadPart), GetCurrentThreadId()));
            if(waitingLength + head + length <= sizeof waiting) {
                memcpy(waiting + waitingLength, when, head);
                memcpy(waiting + waitingLength + head, line, length);
                waitingLength += head + length;
                break;
            }
        }
        WriteWaiting(); // hundreds of lines behind
    }
    if(!logWake || !SetEvent(logWake)) WriteWaiting();
}

void LogFlush() noexcept {
    if(logFile != INVALID_HANDLE_VALUE) WriteWaiting(); // in Windows' hands now: they stay even if GRID is ended this moment
}

} // namespace grid1vr
