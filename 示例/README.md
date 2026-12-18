# 示例

从仓库根目录运行（C 解释器在上一级目录）：

```bash
./iris run 示例/family.irs
./iris run 示例/lists.irs
./iris run 示例/write.irs
./iris run 示例/queens.irs
./iris run 示例/programa.irs
```

| 文件 | 主题 | 预期要点 |
|---|---|---|
| `family.irs` | 事实、递归规则、查询 | `ancestral(ada, Quem)` 依次给出 `bob`、`cy`、`dave`、`eve` |
| `lists.irs` | 列表、`membro`、`anexar`、`comprimento` | 三种颜色、`Tudo = [1, 2, 3, 4]`、`N = 3` |
| `write.irs` | 查询中的副作用与数值比较 | `ada -> bob`、`ada -> cy` 及两次比较的 `isso.` / `não.` |
| `queens.irs` | N 皇后（六皇后） | `Qs = [2, 4, 6, 1, 3, 5]` 等四组解 |
| `programa.irs` | 命令式：递归阶乘、循环、条件、读文件 | `fatorial(6) = 720`、`soma 1..10 = 55`、`linhas = 3` 等九行 |
| `dados.txt` | `programa.irs` 读取的文本数据 | `alfa`、`beta`、`gama` 三行 |

`programa.irs` 按相对路径 `示例/dados.txt` 读取文件，因此要在仓库根目录运行；`Iris.app` 的工作目录 `Contents/Resources` 里也带有这份数据，双击运行时同样可用。默认 TUI/图形浏览器的示例选择（`exemplo N`）使用嵌入源码，不读取这里的 `.irs` 文件；修改示例源码后要重新 `make` 才会更新嵌入副本。

语法与写法说明见 [Iris 语言语法与教程](../文档/Iris语言语法.md)。
