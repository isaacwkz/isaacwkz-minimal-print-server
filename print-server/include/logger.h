#pragma once

#include <string>

namespace logger {

enum class Level { Debug, Info, Warn, Error };

// Thread-safe logger writing to stderr. When running under systemd (detected via
// JOURNAL_STREAM), emits sd-daemon severity prefixes (<7>/<6>/<4>/<3>) without
// redundant timestamps so journald records native severity and timestamps.
void log(Level level, const std::string& message);

inline void debug(const std::string& message) { log(Level::Debug, message); }
inline void info(const std::string& message) { log(Level::Info, message); }
inline void warn(const std::string& message) { log(Level::Warn, message); }
inline void error(const std::string& message) { log(Level::Error, message); }

}  // namespace logger
