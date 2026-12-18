# Iris

Iris 是一门以葡萄牙语为关键字、同时内建逻辑式与命令式编程的独立语言。本仓库是它的纯 C 原生实现：Iris 解释器、Tela 界面语言编译器、终端界面、原生图形浏览器和 HTTP 服务都在 C 源码中完成，不调用 Lua、Python、JavaScript 等外部解释器，不使用 WebView 或网页宿主文件，也没有 shell/Python 启动脚本。

- **Iris 语言**：事实、规则、查询、合一、回溯（SLD）；同时支持变量、分支、循环、递归函数和文本文件 I/O。
- **Tela 界面语言**：独立的声明式前端语言，用来描述浏览器界面；有自身的词法、语法、类型检查和编译器。
- **专用浏览器**：终端 ANSI 界面（TUI）与 CoreGraphics/CoreText 自绘的 Cocoa 图形窗口。`Iris.app` 可在 Finder 中双击打开图形浏览器。
- **运行入口**：`iris` 一个可执行文件提供交互式 TUI、CLI、帧导出、Tela 校验和 HTTP 服务。

## 目录结构

```text
Iris/
├── README.md                        项目入口
├── LICENSE
├── .gitignore                       忽略 build/ 等构建产物
├── Makefile                         构建入口（cc + C 嵌入工具）
├── iris                             解释器可执行程序（CLI / TUI / HTTP / render）
├── Iris.app/                        双击即开图形浏览器的 macOS 应用包
├── 解释器/
│   ├── README.md
│   └── 源码/                        main.c、lang.c、util.c、iris.h
├── 浏览器/
│   ├── README.md
│   ├── 源码/                        tela.c、ui.c、gfx.c、browser.c 等
│   ├── 界面/terminal.tela           默认 Tela 界面文档
│   └── 截图/                        六种交互状态的 PNG 截图
├── 文档/
│   ├── Iris语言语法.md              教程式语法规则（含学习路线和练习）
│   ├── Tela界面语言语法.md
│   ├── 浏览器使用指南.md
│   ├── 实现与架构.md
│   └── 测试与验证.md
├── 示例/                            五个 .irs 示例与 dados.txt
├── 测试/                            test_iris.c、test_keys.c、test_pty.c
├── 工具/embed.c                     C 资源嵌入工具
├── 打包/Info.plist                  Iris.app 的包元数据
└── build/                           构建中间产物（可重新生成）
```

每个文件夹的文件数均少于 100。解释器只提供 C 语言实现；`源码/` 之外没有其他语言版本或转译实现。默认 Tela 文档和五个示例的文本在构建时写入 `build/resources.h` 并嵌入 `iris`；`浏览器/界面/terminal.tela`、`示例/*.irs` 是可直接编辑的源文件，重新 `make` 即会重新嵌入。示例 5 在运行时按语言语义读取 `示例/dados.txt`。

## 快速开始

要求：macOS 12 或更新版本、Apple Command Line Tools（`cc`、`make`）。没有第三方依赖。

```bash
cd Iris
make                              # 构建 ./iris 与 Iris.app
./iris                            # 进入交互式终端界面（TUI）
./iris ui                         # 同上
./iris ui --dump                  # 输出一帧纯文本（无 ANSI）
./iris ui --dump --width 100 --height 32
./iris ui --tela outro.tela       # 交互式使用另一份 Tela 文档
./iris tela 浏览器/界面/terminal.tela
./iris run 示例/family.irs        # 逻辑示例
./iris run 示例/programa.irs      # 命令式示例：递归、循环、文件读取
./iris eval 'facto pai(ada, bob). consultar pai(ada, X).'
./iris eval 'início escrever("olá"). nl. fim.'
./iris browser                    # 打开原生图形浏览器
./iris render --out frame.ppm     # 导出 1020x700 的 PPM 帧（不开窗）
./iris render --out frame.ppm --example 5 --keys 'executar\n'
./iris serve                      # 仅 API 的纯文本服务，默认 127.0.0.1:8109
make test                         # C 端到端回归：230 项
make test-keys                    # 合成 NSEvent 的图形按键解码：11 项
make test-pty                     # 真实伪终端 TTY 交互：34 项（需要可创建 PTY）
```

### 双击运行

- 在 Finder 中双击 `Iris.app`：启动同一个 C 解释器的图形构建 `Iris.app/Contents/MacOS/iris-gui`，打开原生图形浏览器。窗口里可用键盘输入 `executar`、按 Enter 执行，`Esc` 进入帮助；`Cmd-Q` 退出。
- 直接运行 `./iris`（或在终端里启动）：进入 ANSI 交互式 TUI。输入 `sair` 退出并恢复终端颜色，stdin EOF 时正常退出。

`Iris.app` 是标准的 macOS 应用包：里面是 `iris` 的同一个 C 可执行文件、`Info.plist` 和 `Contents/Resources/示例/dados.txt`，没有脚本或包装层。它启动后会把工作目录设为该 `Resources` 目录，因此示例 5 可以直接运行。`iris` 单独复制到其他目录仍可执行 `eval`、`ui --dump` 和内嵌示例，只有显式读取外部文件（`run f.irs`、`--tela f.tela`）时才依赖相应路径。

## 学习路径

1. [Iris 语言语法与教程](文档/Iris语言语法.md)：词法、项、运算符优先级、逻辑与命令式语法、内建函数、示例和练习。按文首“怎样学会 Iris”的顺序阅读即可。
2. [Tela 界面语言语法](文档/Tela界面语言语法.md)：如何用独立声明式语言写自制界面，并验证、渲染。
3. [浏览器使用指南](文档/浏览器使用指南.md)：TUI 命令、图形窗口按键与 `render`、HTTP 接口。
4. [实现与架构](文档/实现与架构.md)：源码分层、资源嵌入、两级求解器/运行时结构与语言限制。
5. [测试与验证](文档/测试与验证.md)：测试方法、覆盖面、图形交互记录与回归用例。

源码入口分别在 [解释器/README.md](解释器/README.md) 和 [浏览器/README.md](浏览器/README.md)；示例说明在 [示例/README.md](示例/README.md)，测试列表在 [测试/README.md](测试/README.md)。

## 最短的 Iris 程序

```iris
% 事实、规则、查询
facto pai(ada, bob).
facto pai(bob, dave).
regra avo(X, Z) quando pai(X, Y), pai(Y, Z).
consultar avo(ada, Quem).
```

保存为 `avo.irs` 后执行 `./iris run avo.irs`，输出 `Quem = dave`。全部关键字和所有语法细节见 [Iris 语言语法与教程](文档/Iris语言语法.md)。

## 构建与源码

`make` 用 `cc -std=c11` 编译 C 的 [工具/embed.c](工具/embed.c) 生成 `build/resources.h`，再编译链接 `iris` 和 `Iris.app`。`make clean` 删除 `build/`、`iris`、`Iris.app`；随后 `make` 可完整重建。图形部分只链接 macOS 自带的 AppKit、Foundation、CoreGraphics、CoreText、CoreFoundation 框架；`Makefile` 之外没有构建脚本。

解释器源码组织：[解释器/源码/main.c](解释器/源码/main.c) 是命令行与 HTTP，[解释器/源码/lang.c](解释器/源码/lang.c) 是 Iris 的词法/语法、合一器、SLD 和命令式运行时，[解释器/源码/util.c](解释器/源码/util.c) 是内存区、UTF-8 与文件读取。浏览器源码在 [浏览器/源码](浏览器/源码)，由 [浏览器/界面/terminal.tela](浏览器/界面/terminal.tela) 描述默认界面。完整的实现说明和限制见 [实现与架构](文档/实现与架构.md)。

## 许可证

本项目以 MIT 许可证发布，详见 [LICENSE](LICENSE)。
