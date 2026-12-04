#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>
#include <vector>

namespace wmove {

// A motion script read from a plain-text file.
//
//   # comments start with '#' or '//'
//   target=记事本          窗口标题（子串匹配，可省略）
//   speed=700             播放速度 px/s（200..1600）
//   ease=cosine           cosine（缓入缓出，默认）或 linear
//   loop=1                播完是否重头再来（默认 0）
//   300,250               一个路径点：屏幕坐标 x,y
//   point=1000,300        等价写法
//   1500 950              只用空格分隔也可以
struct PathScript {
    std::vector<POINT> waypoints;
    std::wstring       targetTitle;
    std::wstring       sourcePath;
    double             speedPxPerSec = 700.0;
    bool               linear = false;
    bool               loop = false;
};

// Parses the file. Returns false and fills `error` on failure; errors carry the
// 1-based line number of the offending line.
bool LoadPathScript(const std::wstring& filePath, PathScript& script, std::wstring& error);

} // namespace wmove
