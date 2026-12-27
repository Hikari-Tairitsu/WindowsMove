#include "gen.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>

namespace wm {

namespace {

// 尾部布局（24 字节）：
//   [u64 offset][u64 size][8B "WMEXE1\0\0"]
// PE 加载器只看 PE 头里记的映像大小，多出来的尾巴它不碰；
// 运行中的 exe 只读自身、写的是副本，所以把自己复制一份也是安全的。
constexpr unsigned char kTrailer[8] = {'W', 'M', 'E', 'X', 'E', '1', 0, 0};
constexpr std::size_t   kTrailerSize = 24;

unsigned long long readU64(const unsigned char* p) {
    unsigned long long v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<unsigned long long>(p[i]) << (8 * i);
    return v;
}

void writeU64(unsigned char* p, unsigned long long v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<unsigned char>((v >> (8 * i)) & 0xFFull);
}

bool readFileBytes(const std::string& path, std::vector<unsigned char>& out, std::string& err) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || f == nullptr) {
        err = "cannot open " + path;
        return false;
    }
    out.clear();
    unsigned char buf[65536];
    std::size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return true;
}

bool selfPath(std::string& out, std::string& err) {
    wchar_t wide[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, wide, static_cast<DWORD>(std::size(wide)));
    if (n == 0 || n >= std::size(wide)) {
        err = "cannot find out where this exe is";
        return false;
    }
    const int need = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(n), nullptr, 0,
                                         nullptr, nullptr);
    std::string s(static_cast<std::size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(n), s.data(), need, nullptr, nullptr);
    out = std::move(s);
    return true;
}

} // namespace

bool bakeToWma(const Program& prog, double stepMs, const std::string& outPath,
               std::string& err) {
    const Sampled sm = bake(prog, stepMs);
    if (!writeWma(sm, outPath, err)) return false;
    std::printf("[WMA] %s  %gms at %gms/step, %zu channels, %zu own windows\n",
                outPath.c_str(), sm.duration, sm.step, sm.channels.size(),
                sm.ownWindows.size());
    return true;
}

bool packExe(const std::string& wmaPath, const std::string& outExe, std::string& err) {
    std::vector<unsigned char> table;
    if (!readFileBytes(wmaPath, table, err)) return false;
    if (table.size() < 8 || std::memcmp(table.data(), "WMA1", 4) != 0) {
        err = wmaPath + " is not a .wma file";
        return false;
    }

    std::string self;
    if (!selfPath(self, err)) return false;
    std::vector<unsigned char> image;
    if (!readFileBytes(self, image, err)) return false;

    unsigned char trailer[kTrailerSize];
    writeU64(trailer + 0, static_cast<unsigned long long>(image.size()));
    writeU64(trailer + 8, static_cast<unsigned long long>(table.size()));
    std::memcpy(trailer + 16, kTrailer, 8);

    FILE* f = nullptr;
    if (fopen_s(&f, outExe.c_str(), "wb") != 0 || f == nullptr) {
        err = "cannot open " + outExe + " for writing";
        return false;
    }
    bool ok = fwrite(image.data(), 1, image.size(), f) == image.size();
    ok = ok && fwrite(table.data(), 1, table.size(), f) == table.size();
    ok = ok && fwrite(trailer, 1, kTrailerSize, f) == kTrailerSize;
    fclose(f);
    if (!ok) {
        err = "short write on " + outExe;
        return false;
    }
    std::printf("[EXE] %s  %zu bytes of table, plays on double-click\n", outExe.c_str(),
                table.size());
    return true;
}

bool loadEmbedded(const void* image, std::size_t size, Sampled& sm, std::string& err) {
    const unsigned char* p = static_cast<const unsigned char*>(image);
    if (p == nullptr || size < kTrailerSize) return false;
    const unsigned char* tail = p + size - kTrailerSize;
    if (std::memcmp(tail + 16, kTrailer, 8) != 0) return false;

    const unsigned long long offset = readU64(tail + 0);
    const unsigned long long bytes  = readU64(tail + 8);
    if (offset > size || bytes > size || offset + bytes > size - kTrailerSize) {
        err = "the embedded table points outside this exe";
        return false;
    }
    if (!readWmaFromMemory(p + offset, static_cast<std::size_t>(bytes), sm, err)) return false;
    return true;
}

bool embeddedSample(Sampled& sm, std::string& err) {
    std::string self;
    if (!selfPath(self, err)) return false;
    std::vector<unsigned char> image;
    if (!readFileBytes(self, image, err)) return false;
    return loadEmbedded(image.data(), image.size(), sm, err);
}

} // namespace wm
