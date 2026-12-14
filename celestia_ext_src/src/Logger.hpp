#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace celog {

inline void Write(const char* fmt, ...) {
    static std::mutex s_mtx;
    static std::string s_path;
    static bool s_inited = false;

    std::lock_guard<std::mutex> lock(s_mtx);
    if (!s_inited) {
        s_inited = true;
        char buf[MAX_PATH]{};
        const DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
        std::string dir = ".";
        if (len > 0 && len < MAX_PATH) {
            std::string s(buf, len);
            const size_t pos = s.find_last_of("\\/");
            if (pos != std::string::npos) dir = s.substr(0, pos);
        }
        const std::string us = dir + "\\UserSetting";
        CreateDirectoryA(us.c_str(), nullptr);
        s_path = us + "\\CelestiaExt.log";
        FILE* f = std::fopen(s_path.c_str(), "w");
        if (f) std::fclose(f);
    }

    FILE* f = std::fopen(s_path.c_str(), "a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fclose(f);
}

} // namespace celog
