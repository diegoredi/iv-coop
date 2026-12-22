#include "common/logging/timeline.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <mutex>
#include <system_error>

namespace ivcoop::common::logging {
namespace {

std::mutex g_mutex;
std::ofstream g_file;
std::filesystem::path g_path;
uintmax_t g_written = 0;
bool g_full = false;

} // namespace

bool OpenTimelineFile(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file.is_open()) g_file.close();
    g_path.clear();
    g_written = 0;
    g_full = false;

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (std::filesystem::exists(path, ec)) {
        auto previous = path;
        previous.replace_filename(path.stem().string() + ".previous" + path.extension().string());
        std::filesystem::remove(previous, ec);
        std::filesystem::rename(path, previous, ec);
    }
    g_file.open(path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!g_file.is_open()) return false;
    g_path = path;
    return true;
}

void CloseTimelineFile() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file.is_open()) g_file.close();
    g_path.clear();
}

bool TimelineOpen() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_file.is_open() && !g_full;
}

std::filesystem::path TimelinePath() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_path;
}

void WriteTimeline(std::string_view block) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_file.is_open() || g_full || block.empty()) return;
    if (g_written + block.size() > kTimelineMaxBytes) {
        g_file << "Timeline full (" << (kTimelineMaxBytes >> 20) << " MB): nothing more is recorded until the game restarts.\n";
        g_file.flush();
        g_full = true;
        return;
    }
    g_file.write(block.data(), static_cast<std::streamsize>(block.size()));
    g_file.flush(); // the game may crash at any moment: keep every second written so far
    g_written += block.size();
}

std::string TimelineClock() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
    return text;
}

} // namespace ivcoop::common::logging
