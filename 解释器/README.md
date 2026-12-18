# Iris 解释器

本目录是 Iris 语言的 C11 解释器实现。Iris 只有 C 语言版本，没有其他语言版本或转译实现。可执行程序位于仓库根目录的 `../iris`；其中也包含交互式 TUI、命令行分发、HTTP 服务和 `render` 入口。

## 源码

| 文件 | 内容 |
|---|---|
| `源码/lang.c` | Iris 词法分析器、项、Pratt 表达式解析、Clause/Query/Stmt AST、合一器（trail 回滚、occurs check）、SLD 深度优先求解器、算术与逻辑内建、命令式运行时和文件 I/O |
| `源码/main.c` | 命令行处理、`run`/`eval`/`ui`/`tela`/`browser`/`render`/`serve` 入口、BSD socket 纯文本 HTTP 服务、`Iris.app` 启动逻辑 |
| `源码/util.c` | arena 分配器、可增长文本缓冲、UTF-8 编解码和遍历、Unicode 空白裁剪、文件读取 |
| `源码/iris.h` | 三个模块共享的接口；Tela 类型与结构也定义在这里 |

界面相关的源码在 `../浏览器/源码/`：`tela.c` 独立实现 Tela 界面语言；`ui.c` 是 TUI；`gfx.c`/`browser.c` 是原生图形浏览器。`Makefile` 把解释器与浏览器模块一起编译成单个 `iris`。默认 Tela 文档和示例在构建时由 `工具/embed.c` 嵌入 `build/resources.h`。

## 构建和运行

在仓库根目录执行：

```bash
make                   # 生成 iris 与 Iris.app
./iris eval 'consultar X é 2 + 3 * 4.'
./iris run 示例/family.irs
./iris                 # 交互式终端界面
./iris browser         # 原生图形窗口
```

构建与运行要求、完整命令见仓库 [README.md](../README.md)，语言规则见 [Iris 语言语法与教程](../文档/Iris语言语法.md)。`make test`、`make test-keys`、`make test-pty` 分别运行 C 端到端测试、合成 `NSEvent` 按键解码测试和真实伪终端测试。

## 范围

- 语言：逻辑式（事实、规则、查询、合一、回溯）与命令式（变量、分支、循环、函数）由同一个纯 C 解释器进程支持，但各自使用独立的执行路径与命名空间；具体规则见语法文档。
- 算术：Iris 整数是 64 位有符号；实数使用系统 `double`。递归/求解/循环均有上限，详见 [实现与架构](../文档/实现与架构.md)。
- 文件：`ler_ficheiro`、`gravar_ficheiro`、`existe_ficheiro` 只处理文本/普通文件；命令式示例 `示例/programa.irs` 会读取 `示例/dados.txt`。
- HTTP：`serve` 只为本机测试/自动化提供纯文本接口。

## 编译结构

一次 `iris_execute` 调用的 AST、项和生命周期内的值都放在一个 arena 中，返回文本后整体释放。逻辑求解器 `Solver` 与命令式运行时 `Runtime` 是独立的执行路径：查询只访问子句库（`Database`）及逻辑内建，`início`/`funcao` 才访问命令式作用域与函数表。`funcao` 与规则都先全部登记，再按源码顺序执行查询和主程序块。
