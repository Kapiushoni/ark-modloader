// Logging to logcat (tag ArkModLoader) and to ArkMods/loader.log.
#pragma once
#include <cstdarg>

namespace logx {
void OpenFile(const char* path);
void Write(int prio, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void WriteV(int prio, const char* prefix, const char* fmt, va_list ap);

// The last lines written, oldest first (i = 0 .. kRecent-1; "" when unused). Lock-free, for the
// crash handler: a line may be torn if it is being written at that moment.
constexpr int kRecent = 40;
const char* Recent(int i);
}  // namespace logx

#define LOG(...)  logx::Write(4 /*INFO*/, __VA_ARGS__)
#define LOGE(...) logx::Write(6 /*ERROR*/, __VA_ARGS__)
