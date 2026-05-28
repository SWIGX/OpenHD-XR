#include "base/log.h"

#include <spdlog/sinks/stdout_color_sinks.h>

#include <mutex>
#include <string>
#include <unordered_map>

namespace gargoyle::base {

namespace {
std::mutex log_mutex;
std::unordered_map<std::string, std::shared_ptr<spdlog::logger>> loggers;
spdlog::level::level_enum default_level = spdlog::level::info;
}  // namespace

void log_init() {
#ifdef NDEBUG
  default_level = spdlog::level::info;
#else
  default_level = spdlog::level::debug;
#endif

  // Pre-initialize the default "gargoyle" logger
  get_logger("gargoyle");
}

std::shared_ptr<spdlog::logger> get_logger(std::string_view subsystem) noexcept {
  std::lock_guard lock(log_mutex);
  std::string name(subsystem);

  auto it = loggers.find(name);
  if (it != loggers.end()) {
    return it->second;
  }

  // Create a new thread-safe, colored stdout logger for this specific subsystem context
  auto logger = spdlog::stdout_color_mt(name);
  logger->set_pattern("[%H:%M:%S.%e] [%^%l%$] [%n] %v");
  logger->set_level(default_level);

  loggers[name] = logger;
  return logger;
}

}  // namespace gargoyle::base
