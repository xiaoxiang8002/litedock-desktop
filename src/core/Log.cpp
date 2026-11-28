#include "pch.h"

#include "core/Log.h"

#include <cstdarg>
#include <cstdio>

namespace litedock {

namespace {
std::mutex g_logMutex;
bool g_fileLogEnabled = false;
std::wstring g_logPath;
}  // namespace

void InitLogging(bool enableFileLog) {
    std::scoped_lock lock(g_logMutex);
    g_fileLogEnabled = enableFileLog;
    if (!enableFileLog) return;

    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path p(exePath);
    g_logPath = (p.parent_path() / L"litedock.log").wstring();
}

void LogMessage(const wchar_t* fmt, ...) {
#if !defined(_DEBUG)
    if (!g_fileLogEnabled) return;
#endif
    wchar_t buf[1024]{};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, ARRAYSIZE(buf), _TRUNCATE, fmt, args);
    va_end(args);

#ifdef _DEBUG
    OutputDebugStringW(buf);
    OutputDebugStringW(L"\n");
#endif

    std::scoped_lock lock(g_logMutex);
    if (!g_fileLogEnabled || g_logPath.empty()) return;

    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath.c_str(), L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        fwprintf(f, L"[%02u:%02u:%02u.%03u] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
        fclose(f);
    }
}

namespace {

// Appends UTF-8 text without going through the CRT heap: the heap may be corrupted at this point.
void AppendCrashText(HANDLE file, const wchar_t* text) noexcept {
    char utf8[1024]{};
    const int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
    if (len <= 1) return;
    DWORD written = 0;
    WriteFile(file, utf8, static_cast<DWORD>(len - 1), &written, nullptr);
}

// Writes "<module>+<offset>" for a code address. False when the address is outside every loaded module.
bool AppendCrashAddress(HANDLE file, DWORD64 address) noexcept {
    if (!address) return false;
    wchar_t name[64] = L"?";
    HMODULE module = nullptr;
    const auto* addressPtr = reinterpret_cast<const void*>(static_cast<uintptr_t>(address));
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(addressPtr), &module)) {
        wchar_t path[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(module, path, MAX_PATH);
        const wchar_t* base = path;
        for (DWORD i = 0; i < n; ++i) {
            if (path[i] == L'\\' || path[i] == L'/') base = path + i + 1;
        }
        wcsncpy_s(name, base, _TRUNCATE);
        address -= reinterpret_cast<DWORD64>(module);
    } else {
        return false;
    }
    wchar_t line[160]{};
    _snwprintf_s(line, _TRUNCATE, L"    %s+0x%llX\r\n", name, static_cast<unsigned long long>(address));
    AppendCrashText(file, line);
    return true;
}

// Follows x64 unwind data from the faulting context up through the callers.
void AppendCrashStack(HANDLE file, const CONTEXT* context) noexcept {
    __try {
        alignas(16) CONTEXT ctx = *context;
        for (int frame = 0; frame < 48; ++frame) {
            if (!ctx.Rip || !AppendCrashAddress(file, ctx.Rip)) break;
            DWORD64 imageBase = 0;
            const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
            if (!function) {
                // Leaf frame without unwind info: the return address sits on top of the stack.
                ctx.Rip = *reinterpret_cast<const DWORD64*>(static_cast<uintptr_t>(ctx.Rsp));
                ctx.Rsp += sizeof(DWORD64);
                continue;
            }
            PVOID handlerData = nullptr;
            DWORD64 establisherFrame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, function, &ctx, &handlerData,
                             &establisherFrame, nullptr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        AppendCrashText(file, L"    <stack walk aborted>\r\n");
    }
}

void WriteCrashReportImpl(EXCEPTION_POINTERS* info) {
    // <exe dir>\LiteDock-crash.log
    wchar_t path[MAX_PATH + 40]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    DWORD lastSeparator = 0;
    for (DWORD i = 0; i < n; ++i) {
        if (path[i] == L'\\') lastSeparator = i;
    }
    wcscpy_s(path + lastSeparator + 1, 24, L"LiteDock-crash.log");
    const HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    DWORD code = 0;
    DWORD flags = 0;
    DWORD64 address = 0;
    if (info && info->ExceptionRecord) {
        code = info->ExceptionRecord->ExceptionCode;
        flags = info->ExceptionRecord->ExceptionFlags;
        address = reinterpret_cast<DWORD64>(info->ExceptionRecord->ExceptionAddress);
    }
    wchar_t header[320]{};
    _snwprintf_s(header, _TRUNCATE,
                 L"[%04u-%02u-%02u %02u:%02u:%02u] unhandled exception 0x%08lX (flags 0x%08lX) pid=%lu "
                 L"tid=%lu\r\n",
                 now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, code, flags,
                 GetCurrentProcessId(), GetCurrentThreadId());
    AppendCrashText(file, header);
    AppendCrashText(file, L"  stack:\r\n");
    if (address) AppendCrashAddress(file, address);
    if (info && info->ContextRecord) AppendCrashStack(file, info->ContextRecord);
    AppendCrashText(file, L"\r\n");
    CloseHandle(file);
}

}  // namespace

void WriteCrashReport(EXCEPTION_POINTERS* info) noexcept {
    __try {
        WriteCrashReportImpl(info);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Nothing more can be done here; the caller still restores the taskbar.
    }
}

}  // namespace litedock
