#include "vulkan13emu/log.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace v13e {
namespace {

LogLevel parse_level(const char* s) {
    if (!s) return LogLevel::warn;
    std::string v(s);
    if (v == "off" || v == "0") return LogLevel::off;
    if (v == "error" || v == "1") return LogLevel::error;
    if (v == "warn" || v == "2") return LogLevel::warn;
    if (v == "info" || v == "3") return LogLevel::info;
    if (v == "debug" || v == "4") return LogLevel::debug;
    return LogLevel::warn;
}

std::atomic<int>& level_storage() {
    static std::atomic<int> lvl{static_cast<int>(parse_level(std::getenv("V13E_LOG")))};
    return lvl;
}

std::mutex g_mutex;
void (*g_sink)(LogLevel, const char*) = nullptr;
std::FILE* g_file = nullptr;
bool g_file_init = false;

const char* tag(LogLevel l) {
    switch (l) {
    case LogLevel::error: return "ERROR";
    case LogLevel::warn: return "WARN ";
    case LogLevel::info: return "INFO ";
    case LogLevel::debug: return "DEBUG";
    default: return "";
    }
}

} // namespace

LogLevel log_level() { return static_cast<LogLevel>(level_storage().load(std::memory_order_relaxed)); }
void set_log_level(LogLevel l) { level_storage().store(static_cast<int>(l)); }

void set_log_sink(void (*sink)(LogLevel, const char*)) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_sink = sink;
}

void log_write(LogLevel l, const char* fmt, ...) {
    char body[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    char line[1100];
    std::snprintf(line, sizeof line, "[Vulkan13Emu %s] %s\n", tag(l), body);

    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_sink) { g_sink(l, line); return; }
    if (!g_file_init) {
        g_file_init = true;
        if (const char* path = std::getenv("V13E_LOG_FILE")) g_file = std::fopen(path, "a");
    }
    std::FILE* out = g_file ? g_file : stderr;
    std::fputs(line, out);
    std::fflush(out);
#if defined(_WIN32)
    OutputDebugStringA(line);
#endif
}

} // namespace v13e
