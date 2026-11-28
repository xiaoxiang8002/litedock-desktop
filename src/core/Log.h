#pragma once

namespace litedock {

void InitLogging(bool enableFileLog);
void LogMessage(const wchar_t* fmt, ...);
// Appends exception code and stack (module+offset) of an unhandled exception to
// <exe dir>\LiteDock-crash.log. Independent of InitLogging and safe on a corrupted heap.
void WriteCrashReport(EXCEPTION_POINTERS* info) noexcept;

}  // namespace litedock

#define LD_LOG(...) ::litedock::LogMessage(__VA_ARGS__)
