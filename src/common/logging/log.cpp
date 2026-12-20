#include "common/logging/log.hpp"

#include <chrono>
#include <deque>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ivcoop::common::logging {
namespace {

std::mutex g_mutex;
std::ofstream g_file;
std::filesystem::path g_path;
std::deque<std::string> g_recent;
constexpr size_t kRecentLines = 60;

const char* LevelTag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Warn: return "WARN ";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Info:
        default: return "INFO ";
    }
}

std::string Timestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32]{};
    const size_t len = std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    char out[48]{};
    std::snprintf(out, sizeof(out), "%.*s.%03d", static_cast<int>(len), buf, static_cast<int>(ms));
    return out;
}

} // namespace

bool OpenLogFile(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file.is_open()) g_file.close();
    g_path.clear();

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (std::filesystem::exists(path, ec)) {
        auto previous = path;
        previous.replace_filename(path.stem().string() + ".previous" + path.extension().string());
        std::filesystem::remove(previous, ec);
        std::filesystem::rename(path, previous, ec);
    }

    g_file.open(path, std::ios::out | std::ios::trunc);
    if (!g_file.is_open()) return false;
    g_path = path;
    return true;
}

void CloseLogFile() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file.is_open()) g_file.close();
    g_path.clear();
}

std::filesystem::path CurrentLogPath() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_path;
}

bool TryGetRecentLogLines(std::vector<std::string>& out) {
    std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return false;
    out.assign(g_recent.begin(), g_recent.end());
    return true;
}

void Log(LogLevel level, std::string_view message) {
    std::string line = Timestamp();
    line += " [";
    line += LevelTag(level);
    line += "] ";
    line += message;
    line += '\n';

    std::lock_guard<std::mutex> lock(g_mutex);
    g_recent.push_back(line.substr(0, line.size() - 1));
    if (g_recent.size() > kRecentLines) g_recent.pop_front();
    if (g_file.is_open()) {
        g_file << line;
        g_file.flush(); // The game may crash at any moment; never lose the last lines.
    }
#ifdef _WIN32
    const std::string debug = "IV-COOP: " + line;
    OutputDebugStringA(debug.c_str());
#endif
}

} // namespace ivcoop::common::logging
