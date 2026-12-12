#pragma once

// File system services, phrased without any OS header. The core layers (chart
// loading, error reports, diagnostics) call these instead of CreateFileW &
// friends; implementations live under src/platform/win32.

#include <cstdint>
#include <string>
#include <vector>

namespace wmove {
namespace platform {

// Reads a whole file. Fails on empty files and on anything above `limitBytes`
// (default 8 MB), which is the largest chart this program accepts.
bool ReadAllBytes(const std::wstring& path, std::vector<char>& out,
                  std::wstring& error, size_t limitBytes = 8u * 1024u * 1024u);

// Decodes chart text: UTF-16LE BOM, then UTF-8 (BOM optional), then the ANSI
// code page as a last resort. Returns an empty string when nothing decodes.
std::wstring DecodeText(const std::vector<char>& bytes);

// Writes UTF-8 to `path`, replacing it. A byte-order mark makes Windows editors
// pick UTF-8 reliably, so error reports keep it.
bool WriteUtf8File(const std::wstring& path, const std::wstring& text,
                   bool withBom = true);

bool RemoveFile(const std::wstring& path);
bool FileExists(const std::wstring& path);
bool DirectoryExists(const std::wstring& path);

// Size in bytes, or 0 when the file cannot be queried.
std::uint64_t FileSizeBytes(const std::wstring& path);

// Canonical absolute form (".", ".." and relative segments resolved). Returns
// the input unchanged when it cannot be resolved.
std::wstring AbsolutePath(const std::wstring& path);

// "<dir>/<name>" with a single separator, tolerating either slash in `dir`.
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);

// Directory for scratch files, with a trailing separator. Empty when the OS has
// none to offer.
std::wstring TempDirectory();

} // namespace platform
} // namespace wmove