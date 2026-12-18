# Tela 界面语言语法

Tela 是描述浏览器界面的独立声明式语言。它由 C 实现（`浏览器/源码/tela.c`），与 Iris 程序的词法、语法和值系统分离。下面的内容说明如何写出一份可以验证、渲染的自定义界面文档。

先看一个最小可用的 Tela 文档（保存为 `meu.tela`）：

```tela
ecra iris_tui largura=40 altura=12
tema tinta cor=#d8f3fb
vista sonda rotulo="teste"
janela sonda x=0 y=0 w=100% h=100% tema=tinta
texto marca x=1 y=1 w=20 texto="TELA CUSTOM" estilo=titulo cor=tinta
entrada comando x=0 y=90% w=100% prompt="tela> "
```

运行 `./iris tela meu.tela` 校验并查看摘要，`./iris ui --dump --tela meu.tela` 输出纯文本帧，`./iris ui --tela meu.tela` 则用这份文档进入终端界面。每个坐标和百分比都相对当前终端宽度/高度；先改 `largura`、`altura` 或文字，再重复验证，是学习 Tela 的最快方式。

## 1. 语法

```ebnf
documento    ::= "ecra" ident propriedade+ declaracao*
declaracao   ::= tipo ident propriedade+
propriedade  ::= nome "=" valor
valor        ::= texto | inteiro | percentagem | cor | ident
cor          ::= "#" hexdigito hexdigito hexdigito hexdigito hexdigito hexdigito
```

- 第一条声明必须是 `ecra`，并且整个文档只能有这一个 `ecra`；`largura`、`altura` 是正整数。
- 之后每条声明占一行，或由 `;` 结束。`//` 开始行注释。一个声明内部不能换行续写。
- `ident` 与 `nome` 以 Unicode 字母或 `_` 开头，后续可为字母、数字、`_`、组合重音；不允许连字符。
- 值是：双引号文本（支持 `\n`、`\t`、`\r`、`\"`、`\\`，其他转义保留反斜杠和字符）、整数（可带负号，但坐标不能为负）、百分比（如 `54.5%`；小数只有带 `%` 才合法）、`#rrggbb` 颜色（恰好六个十六进制数字）、或标识符。
- 百分比值只在坐标属性中接受，范围 0%–100%；`largura`、`altura`、`numero` 等要求整数，不能写 `%`。
- 属性顺序任意，但每个节点必须恰好提供下表要求的全部属性；未知属性、重复属性、缺少属性和类型不符分别在编译时报错。

## 2. 节点与属性

| 类型 | 必需属性 | 用途 |
|---|---|---|
| `ecra` | `largura`, `altura` | 默认终端网格尺寸（第一条声明，且唯一） |
| `tema` | `cor`（必须是 `#rrggbb`） | 调色板条目 |
| `vista` | `rotulo` | 可切换视图 |
| `camada` | `vista` | 按同 id 把节点归入视图 |
| `janela` | `x`, `y`, `w`, `h`, `tema` | 根窗口填充 |
| `titulo` | `x`, `y`, `w`, `texto`, `estilo`, `cor` | 加粗标题 |
| `texto` / `texto_dir` | `x`, `y`, `w`, `texto`, `estilo`, `cor` | 左/右对齐文本 |
| `regua` | `x`, `y`, `w` | 水平分隔线 |
| `aba` | `x`, `y`, `w`, `texto`, `vista` | 视图标签；当前项带 `▸` |
| `endereco` | `x`, `y`, `w`, `base`, `caminho` | 地址栏；两段都支持绑定 |
| `estado` | `x`, `y`, `w`, `texto` | 右对齐状态文本 |
| `painel` | `x`, `y`, `w`, `h`, `titulo`, `etiqueta` | 带标题/右侧标签的框 |
| `editor` / `saida` / `exemplos` / `cartoes` / `linhas` / `documentos` | `x`, `y`, `w`, `h` | 编辑器/输出/示例/解答/语法/手册区域 |
| `exemplo` | `numero`, `titulo`, `dica` | 示例目录条目；`numero` 为正整数且不可重复 |
| `linha` | `codigo`, `rotulo` | 快速语法行 |
| `entrada` | `x`, `y`, `w`, `prompt` | 命令行提示 |
| `documento` | `tipo`, `texto` | 手册条目；`tipo` 为 `secao`、`linha`、`comandos` 之一 |
| `comando` | `texto`, `descricao` | 命令词及说明；驱动页脚与手册 |

- `x`、`y` 是相对终端列/行；`w`、`h` 是列/行数。属性值可为非负整数（固定单元格）或百分比（相对当前终端宽/高四舍五入）。坐标原点在左上角。
- `cor` 可以是 `#rrggbb` 或已声明的 `tema` 名；`tema`、`vista`、`camada` 的引用在编译前统一收集并检查，所以主题/视图声明可以出现在引用之后（但 `ecra` 必须第一）。重复的 `tema`/`vista` 名是错误；未知引用是错误。
- `estilo` 是任意标识符；只有 `titulo` 和 `forte` 会加粗。
- `camada id vista=v` 将 id 相同的节点归到视图 `v`；它不包裹子节点。没有 `camada` 的节点属于第一个视图（默认视图）。渲染时，属于默认视图或当前视图的节点都被绘制：默认节点先画，手动视图节点后画（所以手册面板可覆盖主界面）；切回默认视图后手动节点不画。
- `exemplo` 的 `numero` 是 `exemplo N` 命令的编号；目录顺序按声明顺序。
- 一个文档最多 4096 个节点。编译器先做一遍校验（屏幕、主题、视图、重复定义等），再逐个构造节点并输出带行列的错误。

## 3. 绑定占位符

`titulo`、`texto`、`texto_dir`、`endereco`、`estado`、`painel`、`entrada` 的文本可包含 `{nome}` 占位符；渲染每帧时由 TUI 状态替换：

| 占位符 | 值 |
|---|---|
| `{estado}` | 当前状态文本 |
| `{sessao}` | 当前视图标签 |
| `{cursor}` | `lin N`（源码行数） |
| `{tamanho}` | `宽x高` |
| `{exemplo}` | 当前示例标题或 `livre` |
| `{sol_etiqueta}` | 当前解答计数标记 |
| `{consola_etiqueta}` | 输出区标签（如 `erro`、`saída · 4 linhas`） |
| `{comandos}` | 所有 `comando` 词以 ` · ` 连接 |

未知的 `{名字}` 和没有配对 `}` 的文本按原样显示；占位符替换产生的文本不会再次展开。

`./iris tela f.tela` 的输出摘要包含语言版本、屏幕尺寸、节点/主题/视图/示例/命令计数、视图标签及组件计数；`./iris ui --dump --tela f.tela` 使用自定义文档画一帧纯文本。