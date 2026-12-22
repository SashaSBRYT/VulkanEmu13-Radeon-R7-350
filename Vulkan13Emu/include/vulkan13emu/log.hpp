#pragma once
// Thread-safe logger. Controlled by environment:
//   V13E_LOG       = off | error | warn | info | debug   (default: warn)
//   V13E_LOG_FILE  = path (default: stderr; on Windows also OutputDebugString)
#include <cstdarg>

namespace v13e {

enum class LogLevel { off = 0, error = 1, warn = 2, info = 3, debug = 4 };

LogLevel log_level();
void set_log_level(LogLevel l);
// Test hook: when set, every formatted line is delivered here instead of stderr.
void set_log_sink(void (*sink)(LogLevel, const char*));
void log_write(LogLevel l, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

} // namespace v13e

#define V13E_LOG(level, ...) \
    do { if (::v13e::log_level() >= (level)) ::v13e::log_write((level), __VA_ARGS__); } while (0)
#define V13E_ERROR(...) V13E_LOG(::v13e::LogLevel::error, __VA_ARGS__)
#define V13E_WARN(...)  V13E_LOG(::v13e::LogLevel::warn, __VA_ARGS__)
#define V13E_INFO(...)  V13E_LOG(::v13e::LogLevel::info, __VA_ARGS__)
#define V13E_DEBUG(...) V13E_LOG(::v13e::LogLevel::debug, __VA_ARGS__)
