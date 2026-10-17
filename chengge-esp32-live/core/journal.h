#pragma once
#include <functional>
#include <string>
namespace live {
struct JournalScan {
  bool exists = false, valid = true, incomplete_tail = false;
  size_t valid_bytes = 0, total_bytes = 0, lines = 0;
};
// No formatting/deletion. A complete invalid line is a hard error. Only an
// interrupted final line may be truncated separately, after reporting it.
JournalScan scan_journal(const char *path, const std::function<bool(const std::string &)> &visit,
                         const std::function<void()> &progress = {});
// Descriptor-only I/O: allocation/open failures return errors, never allocate FILE locks.
bool append_journal_line(const char *path, const std::string &row);
bool reset_journal(const char *path);
bool truncate_incomplete_tail(const char *path, const JournalScan &scan);
} // namespace live
