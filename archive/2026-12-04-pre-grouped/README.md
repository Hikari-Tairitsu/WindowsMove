# 归档：2026-12-04 / pre-grouped

这里是「六组对象写法变成唯一语法」之前的完整快照，对应提交 `ca032ee`
（tag：`archive-pre-grouped`，另外还有一份仓库外的 zip：
`D:\Sort - Disk D\Works\Projects\Mine\WindowsMove-archive\WindowsMove-ca032ee-2026-12-04.zip`）。

内容：

| 目录 | 是什么 |
| --- | --- |
| `src/` | 当时的一套源码：legacy + grouped 双解析器、`Syntax:` 头部指令、面板语法下拉、`--syntax` 参数 |
| `charts/` | 当时 27 份旧写法（legacy）示例谱面，以及它们编译出来的 `.wmb` |
| `SYNTAX.md` | 当时的语法文档（新旧两套写法并存的那一版） |

## 注意

* 这份代码**不参与构建**。`build.bat` 只编译仓库根目录的 `src/`，这里的副本只是留档。
* 里面的示例谱面用的是旧扁平参数（`x:` / `y:` / `width:` / `shape:` / `color:` …），
  现在的解析器只认六组写法，直接 `--check archive\...` 会报「addObject 不支持参数 x」，
  这是预期行为，不是坏文件。
* 它的价值在“当时的语义长什么样”：如果哪天要确认某个旧写法原本怎么算（例如
  `transparent` 与颜色 alpha 的乘法、`scale` 围绕中心的反推、`addShape` 资源的半径规则），
  翻这里的 `src/chart.cpp` 和 `SYNTAX.md` 比翻提交历史快。

想真正跑这份旧代码，用 tag 开一个 worktree 就行：

```
git worktree add ..\WindowsMove-pre-grouped archive-pre-grouped
```