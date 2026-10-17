#include "journal.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
namespace live {
static int open_file(const char *path, int flags) {
  int fd;
  do { fd = open(path, flags, 0600); } while (fd < 0 && errno == EINTR);
  return fd;
}
// Do not retry close: an interrupted close may already have released the fd.
static bool sync_close(int fd, bool ok) {
  int result;
  do { result = fsync(fd); } while (result < 0 && errno == EINTR);
  const bool synced = result == 0;
  const bool closed = close(fd) == 0;
  return ok && synced && closed;
}
static bool write_all(int fd, const char *data, size_t size) {
  while (size) {
    ssize_t n = write(fd, data, size);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    data += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}
JournalScan scan_journal(const char *path, const std::function<bool(const std::string &)> &visit,
                         const std::function<void()> &progress) {
  JournalScan s;
  int fd = open_file(path, O_RDONLY);
  if (fd < 0) {
    s.valid = errno == ENOENT;
    return s;
  }
  s.exists = true;
  std::string line;
  line.reserve(4096);
  char buffer[4096];
  while (s.valid) {
    // The board yields between bounded reads; no watchdog timeout extension.
    if (progress) progress();
    ssize_t n = read(fd, buffer, sizeof(buffer));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) { s.valid = false; break; }
    if (n == 0) break;
    for (ssize_t i = 0; i < n; ++i) {
      unsigned char ch = static_cast<unsigned char>(buffer[i]);
      ++s.total_bytes;
      if (ch == '\n') {
        if (line.empty() || !visit(line)) { s.valid = false; break; }
        ++s.lines;
        s.valid_bytes = s.total_bytes;
        line.clear();
      } else {
        if (ch == 0 || line.size() >= 65535) { s.valid = false; break; }
        line += char(ch);
      }
    }
  }
  if (s.valid && !line.empty()) s.incomplete_tail = true;
  if (close(fd) != 0) s.valid = false;
  return s;
}
bool append_journal_line(const char *path, const std::string &row) {
  if (row.empty() || row.size() > 65535 || row.find_first_of("\r\n") != std::string::npos ||
      row.find('\0') != std::string::npos) return false;
  int fd = open_file(path, O_WRONLY | O_CREAT | O_APPEND);
  if (fd < 0) return false;
  bool ok = write_all(fd, row.data(), row.size()) && write_all(fd, "\n", 1);
  return sync_close(fd, ok);
}
bool reset_journal(const char *path) {
  int fd = open_file(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return false;
  return sync_close(fd, true);
}
bool truncate_incomplete_tail(const char *path, const JournalScan &s) {
  if (!s.exists || !s.valid) return false;
  if (!s.incomplete_tail) return true;
  int fd = open_file(path, O_RDWR);
  if (fd < 0) return false;
  return sync_close(fd, ftruncate(fd, s.valid_bytes) == 0);
}
} // namespace live
