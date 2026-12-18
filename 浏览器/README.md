# Iris 专用浏览器

这是 Iris 的专用浏览器，不是通用网页浏览器；它不包含 HTML、CSS、JavaScript、Canvas 或 WebView。同一个 C 程序 `../iris` 提供两种界面：

- **终端界面（TUI）**：读取 `界面/terminal.tela` 的 Tela 界面树，用 Unicode 字符网格和 ANSI truecolor 绘制，逐行接受葡萄牙语命令。
- **原生图形浏览器**：由 `gfx.c` 直接在 RGBA 帧缓冲上用 CoreGraphics/CoreText 绘制，由 `browser.c` 用同一份 Tela 调色板/命令表/状态模型排列界面。`./iris browser` 打开窗口，`./iris render --out frame.ppm` 导出同一套 `browser_paint` 的帧；Finder 里双击仓库根目录的 `Iris.app` 打开图形入口。

## 文件

| 路径 | 内容 |
|---|---|
| `源码/tela.c` | Tela 的独立词法、语法、类型校验、编译器和 `iris tela` 摘要 |
| `源码/ui.c`、`源码/ui.h` | Tela 编译结果到 `Ui` 模型、字符网格 `Frame`、TUI 命令循环、转义绑定、HTTP 界面摘要；逻辑求解与命令式运行仍由 `../解释器/源码/lang.c` 完成 |
| `源码/gfx.c`、`源码/gfx.h` | RGBA Canvas、Cocoa 窗口、CoreGraphics/CoreText 绘制、PPM 导出；以 C 调用 Objective-C runtime，没有 Objective-C 源文件 |
| `源码/browser.c` | 图形浏览器的命令/键盘状态、编辑与帮助叠层、`browser_paint`、`render` 和 `browser` 参数处理 |
| `界面/terminal.tela` | 默认 TUI 的 Tela 源文档；修改后重新 `make` 即可嵌入 `iris` |
| `截图/` | 图形浏览器六种交互状态的 1020×700 PNG 截图 |

`界面/terminal.tela` 是 TUI 的界面来源。`浏览器` 文件夹中的源码也被链接进根目录的 `../iris`，具体编译见根目录 `Makefile`。资源嵌入工具会把默认 Tela 文档、五个示例和 `示例/dados.txt` 的内容生成到 `build/resources.h`。

## 使用

```bash
./iris                  # 终端交互界面
./iris ui --dump        # 默认界面的纯文本帧
./iris tela 浏览器/界面/terminal.tela
./iris ui --dump --tela meu.tela
./iris browser          # 原生图形窗口（1020×700）
./iris render --out frame.ppm --width 900 --height 620 --example 5
```

TUI 命令、图形窗口按键（Enter、Esc、Tab、Backspace、Cmd-Q）、`render --keys`、编辑与帮助叠层的说明见 [浏览器使用指南](../文档/浏览器使用指南.md)。Tela 语法、节点属性与占位符见 [Tela 界面语言语法](../文档/Tela界面语言语法.md)。截图可对照 [文档/测试与验证.md](../文档/测试与验证.md) 的说明。

## 限制

- TUI 逐行输入，不支持按键级编辑、鼠标或滚动；按 Unicode 码点一列排布，不处理 CJK/emoji 的双宽。终端尺寸启动时探测一次。
- 图形浏览器的界面选项以键盘命令输入，没有鼠标点击处理；窗口默认不可缩放。它在没有 WindowServer 的无头 CI 中不可用，但 `render` 仍可使用。
- Tela 是声明式界面语言，没有变量、表达式、循环或函数；手册为静态 Tela 节点。
