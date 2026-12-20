#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ivcoop::common::logging {

enum class LogLevel { Info, Warn, Error };

// Opens (truncates) the diagnostic log file. A previous log at the same path is
// kept as "<stem>.previous<ext>" so the last session survives a restart.
// Thread-safe; returns false if the file could not be opened.
bool OpenLogFile(const std::filesystem::path& path);
void CloseLogFile();
std::filesystem::path CurrentLogPath();

// Thread-safe. Writes a timestamped line to the log file (when open) and to the
// debugger output (OutputDebugString on Windows).
void Log(LogLevel level, std::string_view message);

// Last log lines (oldest first) for crash reports. Uses try_lock so it is safe to call from
// a crash handler even if the crash happened while a log line was being written.
bool TryGetRecentLogLines(std::vector<std::string>& out);

inline void LogInfo(std::string_view message) { Log(LogLevel::Info, message); }
inline void LogWarn(std::string_view message) { Log(LogLevel::Warn, message); }
inline void LogError(std::string_view message) { Log(LogLevel::Error, message); }

} // namespace ivcoop::common::logging
