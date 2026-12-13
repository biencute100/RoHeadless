// port_env.h — setenv/unsetenv shim for the test binaries on Windows.
//
// The unit tests drive behaviour through environment variables. POSIX exposes
// setenv/unsetenv; Windows only has _putenv_s, which overwrites and deletes
// with an empty value. Same call shapes so the test bodies stay untouched.
#pragma once

#if defined(_WIN32)
#include <cstdlib>
#include <string>
#include <windows.h>

inline int setenv(const char* name, const char* value, int /*overwrite*/) {
  return _putenv_s(name, value);
}

inline int unsetenv(const char* name) { return _putenv_s(name, ""); }

// std::filesystem::path::c_str() is wchar_t on Windows; the tests pass one
// straight into setenv. Convert rather than make every call site cast.
#include <filesystem>

inline int setenv(const char* name, const std::filesystem::path& value,
                  int overwrite) {
  const std::string narrow = value.string();
  return setenv(name, narrow.c_str(), overwrite);
}

// A stable scratch path: native Windows binaries cannot open "/tmp", so the
// literals in the test bodies are rewritten at use through this helper.
inline std::string tmpPath(const char* leaf) {
  char buf[MAX_PATH];
  const DWORD n = GetTempPathA(DWORD(sizeof buf), buf);
  std::string dir = n > 0 && n < sizeof buf ? std::string(buf, size_t(n))
                                            : std::string(".");
  while (!dir.empty() && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
  return dir + "\\" + leaf;
}

#define RBX_TMP(leaf) tmpPath(leaf)
#else
#define RBX_TMP(leaf) (leaf)
#endif
