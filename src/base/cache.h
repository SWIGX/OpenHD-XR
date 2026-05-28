#pragma once

#include <cstddef>
#include <new>

namespace gargoyle::base {

#if defined(__cpp_lib_hardware_interference_size)
inline constexpr std::size_t kCacheLineSize = std::hardware_destructive_interference_size;
#else
inline constexpr std::size_t kCacheLineSize = 64;
#endif

}  // namespace gargoyle::base
