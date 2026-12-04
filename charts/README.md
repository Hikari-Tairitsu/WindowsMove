# 示例谱面

`charts\` 下只剩当前语法（六组对象）能跑的谱面。旧写法的 27 份示例连同旧源码一起收在
`archive\2026-12-04-pre-grouped\`，不参与构建，也不在 `--check` 的遍历范围内。

| 文件 | 内容 |
| --- | --- |
| `basic\hello.txt` | 最小谱面：只有 `movePosition` + `controlSize`，没有对象 |
| `window\object-grouped.txt` | 六组对象全要素：铺底、linear 90°、radial、surround、图片填充、旋转 + `center`、竖排双点划线、`template` + `override` |
| `window\images\bg.png` | `object-grouped.txt` 里 `fill: (type: img, …)` 用的示例图 |

跑法：

```
bin\WindowsMove.exe --check charts\basic\hello.txt
bin\WindowsMove.exe --check charts\window\object-grouped.txt
bin\WindowsMove.exe --play  charts\window\object-grouped.txt
```

`object-grouped.txt` 用 `space: view` 挂在 0 号舞台窗上，所以坐标是窗口客户区比例；
想看得清楚就整屏播放。`basic\hello.txt` 直接把 `Target:` 改成你要折腾的窗口标题。

## 旧示例

`archive\2026-12-04-pre-grouped\charts\` 里那 27 份是 pre-grouped 时代的写法。其中 9 份
（`object-*.txt`、`units.txt`、`sweep-reveal.txt`）用了扁平对象参数 / `addShape` / `value:`，
现在会直接报错，例如：

```
[FAIL] 第 13 行：addColor：addColor 不支持参数 “value”
```

另外 20 份不含对象语句（`orbit-demo` / `showcase-*` / `animate-demo` / `easing-demo` /
`parabola-demo` / `group-demo` / `percent-demo` / `state-demo` / `beat-demo` / `clock-*` /
`bind-demo` / `damped-transform` / `reference-demo` / `self-demo` / `transform-demo` /
`window-*`），在新解析器下仍能通过 `--check`，需要时直接从 archive 里拷回来用。

想跑回旧代码本身：`git worktree add ..\WindowsMove-pre-grouped archive-pre-grouped`。