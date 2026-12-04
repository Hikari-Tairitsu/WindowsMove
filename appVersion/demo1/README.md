# demo1 —— 语言重写之前的 WindowsMove

这是把谱面当"数据文件"用的最后一版，**没有** `#module` / `#include` / `#define` / `using`，
生成函数还叫 `addXxx`，谱面后缀还是 `.txt`。

| | |
| --- | --- |
| 来源提交 | `48554c7`（`lang: give charts their own suffix and a real front end` 的父提交） |
| 构建日期 | 2026-12-05 |
| 编译器 | VS 2026 `cl /nologo /EHsc /std:c++20 /utf-8 /W4 /WX` |
| 产物 | `WindowsMove-demo1.exe`（1.4 MB，独立可跑，不需要 `lib\` 或其他依赖） |

## 怎么跑

在本目录下（谱面路径是相对当前目录解析的）：

```
WindowsMove-demo1.exe --check charts\window\object-grouped.txt          只解析，不弹窗
WindowsMove-demo1.exe --play  charts\window\object-grouped.txt          真播一遍
WindowsMove-demo1.exe --play  charts\basic\hello.txt                    最小谱面，记得改 Target:
WindowsMove-demo1.exe --selftest                                       自检
```

`object-grouped.txt` 用 `space: view` 挂在 0 号舞台窗上，坐标是窗口客户区比例，
整屏播放更容易看清。`hello.txt` 直接把 `Target:` 改成你要折腾的窗口标题。

## 和现在的版本差在哪

- 谱面不能拆成模块，也没有 `#define` 出来的库对象；颜色/窗口/对象全靠谱面自己的编号。
- 名字还是 `addColor` / `addObject` / `addWindow` / `addClock`，形状只能写在 `shape:` 组里。
- 谱面后缀 `.txt`，`charts\` 里只有两份示例。

想看当前版本怎么做模块和形状对象，回仓库根目录的 `charts\README.md`。