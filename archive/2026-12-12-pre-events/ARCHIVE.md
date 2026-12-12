# 2026-12-12 存档：事件表改造前的最后一版

事件表把播放从「采样驱动」改成「事件驱动」，牵动格式、编译器、播放器、插件 ABI
四层，改动太大，所以把改之前的最后一版原样留在这里。这一版能编译、能跑、自测全绿。

## 这一版是什么

| 项 | 值 |
| --- | --- |
| 存档提交 | `57fba63`（archive: snapshot the last build before the event table）；源码与 `382a3cf` 逐字节相同 |
| 构建 | `build.bat`，MSVC，`/std:c++20 /W4 /WX`，`[OK] built` |
| 自测 | `WindowsMove.exe --selftest` → `[PASS] 0 failure(s)` |
| 编译文件 | `.wmb` **v14** |
| 插件 ABI | **5**（`object` / `shape` / `function` 三个扩展点） |
| 报错码 | 114 条，五层：`PRE` 8 / `WM` 66 / `PLG` 23 / `BIN` 14 / `RUN` 3 |
| 内核缓动 | 只剩 `linear`（同义 `none`），其余在 `easings.dll` |
| 随构建产出的插件 | `basic-shapes` 1.1、`path-move` 1.0、`easings` 1.0 |

这一版的播放模型是：编译期把每条轨迹采样成固定步长的表（4 ms 一行），
运行时按 `t / step` 取行、插值。`.wmb` 里没有事件的概念。

存档当天在存档目录里直接编译过一次：`[OK] built`，`--selftest` 为 `[PASS] 0 failure(s)`，产物随后删掉。

## 里面有什么

- `src/`、`include/` — 当时的全部源码与插件头文件，一个字没改
- `charts/`、`lib/` — 当时的示例谱面与模块库
- `plugins/` — 三个插件 DLL 的源码
- `docs/` — `SYNTAX.md`、`PLUGINS.md`、`ERRORS.md`
- `build.bat`、`WindowsMove.sln`、`.vcxproj` — 构建入口
- `README.md`、`CHANGELOG.md`、`HANDOFF.txt` — 当时的文档与流水

`bin/`、`obj/` 没有留：它们是构建产物，跑一次 `build.bat` 就有。

## 怎么用

要回到这一版，最稳的不是读这里的文件，而是切标签：

```
git switch --detach pre-events-2026-12-12
```

想就地编译这份副本，把整个目录当成仓库根目录用即可（`build.bat` 用的是相对路径），
或者按 `.vcxproj` 打开解法。产物会落在本目录的 `bin\`，不影响主仓库。

## 留给下一版的对照点

1. 事件表的 opcode 集合与 `kind` 命名空间（插件名.本地名）。
2. 事件的三能力位 `pure` / `stateful` / `external` 如何落进文件。
3. `self`（`WmEntry.user`）在事件 handler 里的地位，与 `expand` / `curve` 对齐。
4. 装配期错误归 `PLG`、handler 运行期错误归 `RUN` 的分界。
5. 同一个时刻多条事件的排序规则。

这些在 `HANDOFF.txt` 末尾「定稿：事件表方案」一节里有完整记录。