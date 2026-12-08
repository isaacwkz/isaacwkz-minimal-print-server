#include "logger.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>

namespace logger {

namespace {

std::mutex log_mutex;

const char* journalPrefix(Level level) {
  switch (level) {
    case Level::Debug:
      return "<7>";
    case Level::Info:
      return "<6>";
    case Level::Warn:
      return "<4>";
    case Level::Error:
      return "<3>";
  }
  return "<6>";
}

const char* levelLabel(Level level) {
  switch (level) {
    case Level::Debug:
      return "DEBUG";
    case Level::Info:
      return "INFO";
    case Level::Warn:
      return "WARN";
    case Level::Error:
      return "ERROR";
  }
  return "INFO";
}

}  // namespace

void log(Level level, const std::string& message) {
  static const bool use_journal = (std::getenv("JOURNAL_STREAM") != nullptr);

  std::lock_guard<std::mutex> lock(log_mutex);
  if (use_journal) {
    std::fprintf(stderr, "%s%s\n", journalPrefix(level), message.c_str());
  } else {
    std::time_t now = std::time(nullptr);
    std::tm     tm_buf{};
    localtime_r(&now, &tm_buf);
    char time_str[32];
    std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);
    std::fprintf(stderr, "[%s] [%s] %s\n", time_str, levelLabel(level),
                 message.c_str());
  }
  std::fflush(stderr);
}

}  // namespace logger
