#pragma once

// GG_TRY(expr)
//   Evaluates a std::expected-returning expression. If it holds an error,
//   returns from the enclosing function with std::unexpected(error).
//   Use when the success value isn't needed (e.g. std::expected<void, E>).
//
// GG_TRY_ASSIGN(lhs, expr)
//   Same short-circuit, but on success assigns the unwrapped value to `lhs`.
//   Usage forms:
//     GG_TRY_ASSIGN(auto name, foo());
//     GG_TRY_ASSIGN(int x, foo());
//     GG_TRY_ASSIGN(existing_var, foo());
//
// Both macros are MSVC-compatible - they do not rely on the GCC
// statement-expression extension.
//
// The enclosing function's std::expected error type must be constructible
// from the error type of `expr` (typically identical).

#include <expected>
#include <utility>

#define GG_TRY(expr)                                                                                                   \
  do {                                                                                                                 \
    auto&& _gg_r = (expr);                                                                                             \
    if (!_gg_r.has_value())                                                                                            \
      return std::unexpected(std::move(_gg_r).error());                                                                \
  } while (0)

// Internal helpers: produce a unique-per-line temporary name so multiple
// GG_TRY_ASSIGN invocations in the same scope don't collide.
#define GG_TRY_CONCAT_INNER(a, b) a##b
#define GG_TRY_CONCAT(a, b) GG_TRY_CONCAT_INNER(a, b)
#define GG_TRY_TMP GG_TRY_CONCAT(_gg_try_tmp_, __LINE__)

#define GG_TRY_ASSIGN(lhs, expr)                                                                                       \
  auto GG_TRY_TMP = (expr);                                                                                            \
  if (!GG_TRY_TMP.has_value())                                                                                         \
    return std::unexpected(std::move(GG_TRY_TMP).error());                                                             \
  lhs = *std::move(GG_TRY_TMP)
