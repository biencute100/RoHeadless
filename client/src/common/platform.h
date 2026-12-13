// platform.h — POSIX/Windows shim for the client's socket and OS surface.
//
// Upstream targets Linux only. Everything Windows-specific in this port is
// funnelled through here so the call sites keep reading like POSIX:
//
//   socket fd          int   on POSIX, SOCKET on Windows (UINT_PTR)
//   invalid fd         -1    on POSIX, INVALID_SOCKET on Windows
//   ::close            -> closeFd()
//   errno after send   -> socketErrno() / socketErrnoText()
//   AF_UNIX listener   -> local IPC is TCP/loopback on Windows
//   flock() cookie lock-> Win32 named-mutex/file lock
//
// SOCKSIZE / SSIZE_T exist because Windows' ssize_t, socklen_t and
// int-vs-SOCKET comparisons are otherwise a warning farm at /W4.
#pragma once

#include <cstdint>
#include <string>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <io.h>
#include <direct.h>

#include <cstdlib>

// Winsock needs process-wide init before the first socket()/getaddrinfo().
// One refcounted call site; harmless when called repeatedly.
namespace rbx {
namespace platform {
inline bool netInit() {
  static struct Guard {
    bool ok = false;
    Guard() {
      WSADATA w;
      ok = WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }
    ~Guard() {
      if (ok) WSACleanup();
    }
  } g;
  return g.ok;
}
} // namespace platform
} // namespace rbx

using sockfd_t = SOCKET;
using socksize_t = int;
using ssize_t = SSIZE_T;

static constexpr sockfd_t kInvalidFd = INVALID_SOCKET;

inline bool fdValid(sockfd_t f) { return f != INVALID_SOCKET; }

inline void closeFd(sockfd_t& f) {
  if (f != INVALID_SOCKET) {
    closesocket(f);
    f = INVALID_SOCKET;
  }
}

// Windows has no errno for sockets; WSA errors are what a failed send reports.
inline int socketErrno() { return WSAGetLastError(); }

inline std::string socketErrnoText(int e) {
  char* buf = nullptr;
  const DWORD n = FormatMessageA(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, DWORD(e), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<LPSTR>(&buf), 0, nullptr);
  std::string s = n && buf ? std::string(buf, n) : std::string();
  if (buf) LocalFree(buf);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
    s.pop_back();
  return s.empty() ? ("wsa error " + std::to_string(e)) : s;
}

// MSG_NOSIGNAL does not exist: Winsock never raises SIGPIPE on send.
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// MSG_DONTWAIT is POSIX-only. POSIX keeps using the flag (cheaper than an
// fcntl round trip per datagram); Windows relies on the FIONBIO toggle.
namespace rbx {
namespace platform {
#if defined(_WIN32)
inline int drainFlags() { return 0; }
#else
inline int drainFlags() { return MSG_DONTWAIT; }
#endif
} // namespace platform
} // namespace rbx

namespace rbx {
namespace platform {
// Toggle blocking mode. On Windows this is ioctlsocket(FIONBIO); on POSIX it
// is O_NONBLOCK via fcntl. Returns false when the call was rejected.
inline bool setNonBlocking(sockfd_t f, bool on) {
  if (!fdValid(f)) return false;
  u_long mode = on ? 1UL : 0UL;
  return ioctlsocket(f, FIONBIO, &mode) == 0;
}
} // namespace platform
} // namespace rbx

#else // POSIX

#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <cerrno>
#include <cstring>

using sockfd_t = int;
using socksize_t = socklen_t;

static constexpr sockfd_t kInvalidFd = -1;

inline bool fdValid(sockfd_t f) { return f >= 0; }

inline void closeFd(sockfd_t& f) {
  if (f >= 0) {
    ::close(f);
    f = -1;
  }
}

inline int socketErrno() { return errno; }
inline std::string socketErrnoText(int e) { return std::strerror(e); }

namespace rbx {
namespace platform {
inline bool netInit() { return true; }
inline int drainFlags() { return MSG_DONTWAIT; }
} // namespace platform
} // namespace rbx

// POSIX non-blocking is O_NONBLOCK; expose the same toggle shape.
namespace rbx {
namespace platform {
inline bool setNonBlocking(sockfd_t f, bool on) {
  if (f < 0) return false;
  const int fl = fcntl(f, F_GETFL, 0);
  if (fl < 0) return false;
  const int want = on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK);
  return fcntl(f, F_SETFL, want) == 0;
}
} // namespace platform
} // namespace rbx

#endif
