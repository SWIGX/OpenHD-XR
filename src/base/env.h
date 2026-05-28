#pragma once

// Boolean-ish environment variable read, centralizing the GARGOYLE_*_DIAG
// flag parsing that several diagnostic gates need so the platform branch
// lives in one place. Returns true when the variable is set to a non-empty
// value whose first character is not '0' (so "0", "", and unset are false;
// "1", "true", "on", etc. are true).
//
// Header-only and free of <windows.h>: uses _dupenv_s on MSVC and getenv
// elsewhere. Callers typically cache the result in a function-local
// `static bool const`.

#include <cstdlib>

namespace gargoyle::base {

[[nodiscard]] inline bool env_flag(char const* name) noexcept {
#if defined(_MSC_VER)
  char* value = nullptr;
  std::size_t length = 0;
  if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
    return false;
  }
  // _dupenv_s reports length including the null terminator, so length > 1
  // means a non-empty value.
  bool const result = length > 1 && value[0] != '0';
  std::free(value);
  return result;
#else
  char const* value = std::getenv(name);
  return value != nullptr && value[0] != '\0' && value[0] != '0';
#endif
}

}  // namespace gargoyle::base
