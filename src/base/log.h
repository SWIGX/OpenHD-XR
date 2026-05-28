#pragma once

#define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_TRACE

#include <spdlog/spdlog.h>

#include <memory>
#include <string_view>

namespace gargoyle::base {

// Call once at program start. Installs a color stdout sink and sets the default
// log level (debug in Debug builds, info in Release).
void log_init();

// Retrieves or creates a thread-safe named color logger for a given subsystem.
std::shared_ptr<spdlog::logger> get_logger(std::string_view subsystem) noexcept;

}  // namespace gargoyle::base

// Define a default log context if none is defined in the file before including log.h
#ifndef GG_LOG_CONTEXT
#define GG_LOG_CONTEXT "gargoyle"
#endif

// Subsystem-aware logging macros that automatically resolve to the file-specific GG_LOG_CONTEXT
#define GG_TRACE(...) SPDLOG_LOGGER_TRACE(::gargoyle::base::get_logger(GG_LOG_CONTEXT), __VA_ARGS__)
#define GG_DEBUG(...) SPDLOG_LOGGER_DEBUG(::gargoyle::base::get_logger(GG_LOG_CONTEXT), __VA_ARGS__)
#define GG_INFO(...) SPDLOG_LOGGER_INFO(::gargoyle::base::get_logger(GG_LOG_CONTEXT), __VA_ARGS__)
#define GG_WARN(...) SPDLOG_LOGGER_WARN(::gargoyle::base::get_logger(GG_LOG_CONTEXT), __VA_ARGS__)
#define GG_ERROR(...) SPDLOG_LOGGER_ERROR(::gargoyle::base::get_logger(GG_LOG_CONTEXT), __VA_ARGS__)
