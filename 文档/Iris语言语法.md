# Iris 语言语法与教程

Iris 用葡萄牙语单词作为关键字，同时支持逻辑式（事实、规则、查询）和命令式（变量、分支、循环、函数）两种写法。本文先给出一条可运行的学习路线，然后给出完整语法规则、语义说明、示例与练习。

## 怎样学会 Iris

1. **先运行，再读规则。** 在项目根目录执行 `./iris run 示例/family.irs`，看到四行 `Quem = …`，再打开 `示例/family.irs` 对照。
2. **学逻辑部分。** 读下面的第 1–3 节掌握词法与项，再读第 4 节写事实、规则和查询。把 `示例/family.irs` 中最后一行改成 `consultar ancestral(ada, Quem).`，观察回溯输出。
3. **学命令式部分。** 读第 5 节，用 `seja`、`se`、`enquanto`、`funcao` 写小程序；运行 `./iris run 示例/programa.irs` 对照。
4. **查语法。** 写程序时按第 3 节的优先级表和第 4、5 节的内建表查写法。读到错误信息时，先用行号定位出错条目。
5. **做练习。** 文末有从易到难的练习，可在 `示例/` 里新建 `.irs` 文件运行。

一个最小的完整程序：

```iris
% 第一个程序
facto gosta(ada, cafe).
consultar gosta(ada, Quem).
```

把它保存为 `primeiro.irs`，运行 `./iris run primeiro.irs`（保存路径按需调整），应得到：

```text
Quem = cafe
```

每条顶层条目和每条语句都以 `.` 结束；`%` 之后到行尾是注释。葡萄牙语关键字保留重音。下面的规则就是这门语言所接受语法的完整规范。

## 1. 词法

- 源文件是 UTF-8 文本。空行和 ASCII 空白（空格、制表、回车、换行）分隔词法单元。
- 整数是十进制数字串，如 `42`；小数必须带小数点两侧的数字，如 `3.14`。不支持指数、下划线分隔或 `.5` 这类写法。负号是表达式运算符，不是数字字面量的一部分。
- 字符串用双引号括起，可跨行；识别 `\n`、`\t`、`\r`、`\"`、`\\`。其他 `\x` 会丢掉反斜杠并保留 `x`（例如 `\q` 变为 `q`）。未闭合的字符串是带行号的词法错误。
- 标识符以 Unicode 字母或 `_` 开头，后续字符可以是 Unicode 字母、数字、`_` 或组合重音 U+0300–U+036F。`ação`、`estação`、`Época` 都合法。
- **逻辑变量与原子由首字符区分**：首字符为大写 Unicode 字母，或者整个标识符恰为 `_`，就是变量（`X`、`Quem`、`Época`）；否则是原子（`ada`、`pai`、`_nome`）。因此 `_nome` 是原子，不是变量；`_` 每次出现都是一个全新的匿名变量。
- 关键字是小写原子，解析取决于上下文，并不是全局保留字。`facto`、`afirmar`、`regra`、`quando`、`então`、`consultar`、`funcao`、`seja`、`se`、`senão`、`enquanto`、`fazer`、`retornar`、`escrever`、`escrever_linha`、`nl`、`verdadeiro`、`falso`、`isso`、`nada`、`e`、`ou`、`não`、`é`、`módulo` 都在语法中有特定位置。
- 顶层主程序关键字写作 `início`；为方便无重音键盘，也接受同义词 `inicio`。其他带重音的关键字（`então`、`senão`、`é`、`não`、`módulo`）不省略重音。
- `%` **只表示注释**，不是取模运算符；取模一律写 `módulo`。`!=`、`&&`、`||` 不是 Iris 运算符。
- 标点与括号：`(` `)` `[` `]` `|` `,` `.`。点号既结束顶层条目，也结束语句；点号前必须有对应的完整结构。

## 2. 项（term）

```ebnf
termo  ::= inteiro | real | cadeia | variavel | "_"
         | atomo
         | atomo "(" [ termo ( "," termo )* ] ")"
         | "(" termo ")"
         | "[" "]" | "[" termo ( "," termo )* [ "|" termo ] "]"
         | "nada"
         | "-" termo
```

- 复合项写作 `functor(arg1, arg2)`；零参数复合项 `nome()` 与原子 `nome` 都可作为目标，但二者是不同的项。`nada` 在不紧跟 `(` 时是空列表；`nada(x)` 是名为 `nada` 的复合项。
- 列表 `[a, b, c]` 等价于 `[a, b, c | nada]`；`[H | T]` 写出头和尾。列表尾可以是任意项，非列表的尾会使列表成为不完整列表；`comprimento` 等内建对不完整列表给出错误。
- 字符串 `"olá"` 是独立值类型，与原子 `olá` 不同；列表、字符串都是不可变值。
- 在一个子句/查询内，同名的大写变量指同一个变量；解析下一个子句或查询时会重新分配变量。匿名变量 `_` 每出现一次就新建一个变量。

## 3. 表达式、运算符与优先级

下表优先级从高到低；除 `**` 为右结合外，其余二元运算符为左结合。解析器把二元运算构造成 `op(lhs, rhs)` 形式的复合项。

| 优先级 | 形式 | 结合性 | 说明 |
|---|---|---|---|
| 80 | 一元 `-` | 前缀 | 取负；操作数按 80 解析，因此 `-2 ** 2` 是 `(-2) ** 2` |
| 70 | `**` | 右 | 幂，结果是实数（浮点格式输出） |
| 60 | `*` `/` `módulo` | 左 | 乘、除、取模；命令式中 `módulo` 仅接受整数操作数，逻辑式规则见 4.1 |
| 50 | `+` `-` | 左 | 加、减 |
| 30 | `=:=` `=\=` `>` `<` `>=` `=<` | 左 | 数值相等/不等/比较；`<=` 是 `=<` 的同义词 |
| 20 | `=`、`é`、`\=`、`não unifica`、`não_unifica` | 左 | 合一、数值求值、不可合一判断 |

补充规则：

- `não unifica` 必须保留中间空格；`não_unifica` 是单个原子，也接受反斜杠写法 `\=`。`não` 在条件中作为前缀时，若紧跟 `unifica` 则按上述中缀运算符处理。
- `<=` 词法上是 `=<` 的别名；文档和示例统一使用 `=<`。`=` 表示相等/合一，**不是** `!=` 或 `==` 的别名。
- 比较和算术运算在同一个表达式里按上表结合；例如 `X é 2 + 3 * 4` 先把 `3 * 4` 算成 12，再算 `2 + 12`。比较一般不应连续书写（`1 < 2 < 3` 会按左结合处理，不表示数学上的三连比较）。
- `e`、`ou`、`não` 这三个条件连接词只在 `se`、`enquanto` 的条件位置按中缀形式识别，优先级从高到低为 `não`、`e`、`ou`；它们会短路并产生布尔结果 `verdadeiro`/`falso`（真值规则见 5.4）。其他表达式位置若要表示同样的逻辑，可以写成复合调用 `e(a,b)`、`ou(a,b)`、`não(a)`。
- 逻辑目标和命令式表达式中的算术类型规则并不完全相同，见第 4、5 节。

## 4. 程序结构与逻辑片段

```ebnf
programa    ::= item*
item        ::= "facto" termo "."
              | "afirmar" termo "."
              | "regra" termo "quando" objetivos "."
              | "regra" "quando" objetivos_nao_vazios "então" termo "."
              | "consultar" objetivos "."
              | "funcao" atomo "(" [ parametros ] ")" bloco "fim" "."
              | ( "início" | "inicio" ) bloco "fim" "."
objetivos   ::= [ termo ( "," termo )* ]
objetivos_nao_vazios ::= termo ( "," termo )*
parametros  ::= atomo ( "," atomo )*
```

- `facto` 与 `afirmar` 完全同义：声明事实 `facto pai(ada, bob).`。事实头通常为零参数原子或复合项。
- 规则有两种语序：直接式 `regra Cabeca quando Corpo.` 与自然式 `regra quando Corpo então Cabeca.`。规则体用逗号分隔多个目标，从左到右求解；一个规则体内可用多个目标等价于逻辑合取。直接式的规则体可以为空（`regra Cabeca quando.`），效果等同于事实；自然式为了避免与后面的 `então` 歧义，至少要写一个目标。空查询 `consultar.` 也合法，它在有解时只输出一次 `isso.`。
- `consultar` 是顶层查询，查询末尾必须有点号；一个文件可以有多条查询。
- 函数声明与主程序块都是顶层条目，不能被嵌套在其他条目里。所有顶层条目解析完成后，**先注册全部事实、规则和函数**，再按文件顺序执行查询与 `início` 块；所以规则和前向函数调用都能看到整个文件中的声明。
- 多个 `início` 块按源码顺序执行，共享同一个命令式根作用域与函数表；前一块 `seja` 声明的根变量在后一块仍可见。每个块都是完整的主程序，`retornar` 在 `início` 中是错误。
- 同一 `(函数名, 参数个数)` 在命令式函数表中不得重复声明；同名不同参数个数视为不同函数。内建名/元数（例如 `escrever/1`、`comprimento/1`）优先于同名用户函数或规则，实际使用时应避免用内建名定义用户项。

### 4.1 逻辑项的类型与算术

逻辑项有变量、原子、整数、实数、字符串、复合项和列表。逻辑变量不可变，只有通过合一绑定；`_G<n>` 是求解器内部变量编号，未绑定查询变量在输出中可能以此形式出现，编号不稳定。

| 运算 | 逻辑目标/表达式中的行为 |
|---|---|
| `=` | 两项合一（可绑定变量）；成功继续，失败不产生该解。启用 occurs check，所以 `X = f(X)` 不会构造循环项，而是合一失败。 |
| `\=`、`não_unifica`、`não unifica` | 若两项可合一则该目标失败，否则成功；不会保留任何绑定。 |
| `é` | 计算右侧数值表达式，并把结果与左侧合一。右侧有未绑定变量、非数值或除零时是错误。`+ - *` 在结果恰为整数（且绝对值小于 10^15）时产生整数，否则产生实数；`/` 与 `**` 产生实数；`módulo` 把操作数转成 64 位整数后取模并产生整数。 |
| `=:=`、`=\=` | 两侧必须都能求值为数值；按数值比较相等/不等，整数和实数的数值相等视为相等。非数值是错误。 |
| `>`、`<`、`>=`、`=<` | 两侧数值比较，满足则成功；否则该目标失败。 |
| `+ - * / módulo **` | 如上；除法除以零是错误，`módulo` 除以零是错误。 |

数值比较在逻辑内建比较中采用双精度语义。浮点显示为十进制近似格式（最多约 15 位有效数字；整数形式的有限浮点值会去掉 `.0`）；不保证二进制浮点运算的精确小数表示。

### 4.2 逻辑内建谓词

| 谓词 | 语义 |
|---|---|
| `escrever/1` | 输出一个项，不换行；顶层字符串按原文输出，其他项按项语法输出（字符串带引号）。 |
| `nl/0` | 输出换行。 |
| `verdadeiro`、`isso`（原子或 `...()` 零元） | 成功。 |
| `falso`（原子或 `falso()`） | 失败。 |
| `=`、`\=`、`é`、`=:=`、`=\=`、`>`、`<`、`>=`、`=<`、`módulo` | 见上表。 |
| `membro(X, Lista)` | `Lista` 在调用时必须已实例化为列表；按从左到右顺序枚举元素，并用 `X` 与每个元素合一。尾部非空时可继续回溯。第二参数未实例化或非列表是错误。 |
| `comprimento(Lista, N)` | `Lista` 是完整列表时计数并与 `N` 合一；`Lista` 是未绑定变量且 `N` 是已知非负整数时，构造含 `N` 个新变量的列表。列表/计数类型不合法是错误。 |
| `anexar(A, B, C)` | `A` 是完整列表时把 `B` 接在后面构造 `C`（`B` 可以是列表或变量）；`A` 是变量且 `C` 是完整列表时，按 `A` 长度从 0 到 C 的长度枚举所有切分。实例化不足是错误。 |

未知的 `名字/元数` 是错误（例如 `predicado desconhecido foo/1`），不是普通失败。逻辑求解深度上限为 4000；每次查询一次性深度优先枚举全部解。

查询输出：有命名变量时每个解输出一行 `Var = valor`（多个变量用 `, ` 分隔），按变量在查询中首次出现的顺序；没有命名变量时只要有解就输出一次 `isso.`；完全无解输出 `não.`。查询正常无解不是错误，退出状态为 0。

## 5. 命令式片段

```ebnf
bloco       ::= instrucao*
instrucao   ::= "seja" atomo "=" expressao "."
              | atomo "=" expressao "."
              | "escrever" "(" [ argumentos ] ")" "."
              | "escrever_linha" "(" [ argumentos ] ")" "."
              | "nl" "."
              | "se" condicao "então" bloco [ "senão" bloco ] "fim" "."
              | "enquanto" condicao "fazer" bloco "fim" "."
              | "retornar" expressao "."
              | expressao "."
argumentos  ::= expressao ( "," expressao )*
```

### 5.1 语句

| 形式 | 规则 |
|---|---|
| `seja x = e.` | 在当前作用域声明/覆盖变量 `x`，初值为 `e`。变量名通常是小写原子；名字里不能使用大写开头的逻辑变量。 |
| `x = e.` | 给最近的同名已声明变量赋值；找不到时是“não declarada; use 'seja'”错误。只有位于语句开头且下一个词法单元是 `=` 时才是赋值；出现在表达式内部的 `=` 是相等判断。 |
| `se cond então ... [senão ...] fim.` | 条件为真执行 then 块，否则执行可选的 else 块；没有 `senão` 时 false 分支为空。 |
| `enquanto cond fazer ... fim.` | 当条件为真时循环执行；条件每次重新求值。每个该循环语句最多 1,000,000 次迭代，超过为错误。 |
| `retornar e.` | 在函数体中结束当前函数并返回 `e` 的值；在 `início` 块中使用是错误。 |
| `escrever(a, b).` | 逐个求值并写出，不插入分隔符也不换行。字符串按原文输出，数字转文本，列表/复合项按项语法。 |
| `escrever_linha(...).` | 同 `escrever`，末尾再换一行。 |
| `nl.` | 只输出换行。 |
| `expressao.` | 求值并丢弃结果；通常用于调用有副作用的函数。 |

**作用域**：调用用户函数时创建一层新的局部作用域，参数用局部变量绑定；函数体内的 `seja` 写入该层（或其内层函数调用层）。`se`、`enquanto` 不创建新作用域，所以其中 `seja` 的变量属于当前函数/根作用域，可以在块结束后继续使用。赋值从内向外找最近的同名声明。根作用域在文件首个 `início` 块前已经存在，并在多个 `início` 块之间保留。递归调用各自有独立局部作用域。函数递归深度上限为 800；函数执行到结尾却没有 `retornar` 是错误。

### 5.2 值与运算

命令式值包括整数、实数、字符串、原子/布尔、列表和复合项。

- `+`、`-`、`*`：两个操作数都是整数时结果是整数，否则是实数；`/` 始终是实数并检查除以零；`módulo` 只接受整数并检查零；`**` 产生实数（调用 C 数学库）。
- 一元 `-` 接受数值。算术运算遇到非数值是错误。
- `=` 判断两个值是否相等：数值允许整数/实数跨类型数值相等；字符串、原子逐字比较；列表逐项比较（长度和尾必须相同）；复合项比较函子和所有参数。列表不按字典序做大小比较。
- `=:=`/`=\=` 要求两侧均为数值（否则错误）；`>`、`<`、`>=`、`=<` 接受两个数值，或两个字符串，或两个原子（按 UTF-8 字节序比较，等价于 Unicode 码点顺序），其他组合是错误。
- 文本内建与文件内建见 5.3。用户函数调用按 `(名字, 实参个数)` 查找；未找到是带行号的错误。

### 5.3 命令式内建函数与文件 I/O

| 形式 | 语义 |
|---|---|
| `ler_ficheiro(caminho)` | 读取 UTF-8 文本文件，返回字符串；打不开或内容不是合法 UTF-8 是带行号的运行时错误。 |
| `gravar_ficheiro(caminho, conteudo)` | 把 `conteudo` 的原始显示文本写入文件（字符串不加引号），返回 `verdadeiro`；I/O 失败是错误。 |
| `existe_ficheiro(caminho)` | 路径存在且是普通文件时返回 `verdadeiro`，否则 `falso`。 |
| `comprimento(texto_ou_lista)` | 字符串按 Unicode 码点数计数；列表按完整列表的元素数计数，不完整列表是错误。 |
| `dividir(texto, separador)` | 按非空分隔符做精确子串切分，返回字符串列表；连续/首尾分隔符会产生空字符串元素；空分隔符是错误。 |
| `concatenar(a, b)` | 返回 `a` 与 `b` 的原始显示文本拼接后的字符串。 |
| `texto(valor)` | 返回 `valor` 的原始显示文本作为字符串。 |
| `aparar(texto)` | 去掉首尾 Unicode 空白，返回字符串。 |

路径参数可以是字符串或原子；接收文本的内建（`aparar`、`dividir` 等）接受字符串或原子，其他类型是错误。文件 I/O 使用 C 标准 I/O，不保留文件句柄。

### 5.4 条件与真值

`se`/`enquanto` 的条件先按 `não` > `e` > `ou` 的优先级解析，再做短路求值；`e`/`ou`/`não` 的结果是 `verdadeiro` 或 `falso`。单个表达式的真值规则为：

- 原子：仅 `verdadeiro` 与 `isso` 为真；`falso` 及其他原子为假。
- 整数/实数：非零为真，零为假。
- 字符串：非空为真，空串为假。
- 列表：元素非空或有尾项时为真，`[]`/`nada` 为假。
- 复合项：为真（但仍必须先成功求值，例如函数调用不能出错）。

逻辑目标不使用这套真值规则：逻辑原子调用是否成功由事实/规则/内建决定，`falso` 失败，`verdadeiro`/`isso` 成功。逻辑变量（大写开头）不能用在命令式表达式里；这会得到带行号错误，并提示 `seja` 用小写名字。

### 5.5 错误与退出码

- Iris 解析、合一、求解和运行时错误统一以 `Erro Iris [linha N]: 说明` 输出，并带具体行号；`run`/`eval` 遇错误退出状态为 1，正常无解或正常执行退出状态为 0。
- Tela 编译错误以 `Erro Tela [linha N, coluna M]: 说明` 输出；`tela` 命令返回 1，`ui --tela` 返回 2。
- 命令行用法错误返回 2。`serve` 绑定端口失败返回 1。查询无解不是错误。
- 函数递归上限 800，逻辑求解深度上限 4000，`enquanto` 每个循环语句上限 1,000,000 次；超过时产生可读错误而不是崩溃。Iris 的整数为 64 位有符号；四则运算的溢出用无符号回绕算术实现，不要依赖溢出语义。

## 6. 示例

**家谱推理（`示例/family.irs`）**

```iris
facto pai(ada, bob).
facto pai(ada, cy).
facto pai(bob, dave).
facto pai(cy, eve).

regra ancestral(X, Y) quando pai(X, Y).
regra ancestral(X, Y) quando pai(X, Z), ancestral(Z, Y).

consultar ancestral(ada, Quem).
```

输出四行：`Quem = bob`、`Quem = cy`、`Quem = dave`、`Quem = eve`。

**列表与回溯（`示例/lists.irs`）**

```iris
facto cor(vermelho).
facto cor(verde).
facto cor(azul).

consultar membro(C, [vermelho, verde, azul]).
consultar anexar([1, 2], [3, 4], Tudo).
consultar comprimento([a, b, c], N).
```

输出依次绑定 `C` 为三个颜色，`Tudo = [1, 2, 3, 4]`，`N = 3`。

**副作用与查询（`示例/write.irs`）**

```iris
facto pai(ada, bob).
facto pai(ada, cy).

consultar pai(X, Y), escrever(X), escrever(" -> "), escrever(Y), nl.
consultar 3 < 4.
consultar 3 > 4.
```

前两条查询依次输出 `ada -> bob`、`X = ada, Y = bob`、`ada -> cy`、`X = ada, Y = cy`；后两条查询分别输出 `isso.` 和 `não.`。

**N 皇后（`示例/queens.irs`）**

```iris
regra intervalo(Lo, Hi, nada) quando Lo > Hi.
regra intervalo(Lo, Hi, [Lo|Resto]) quando Lo =< Hi, Seguinte é Lo + 1, intervalo(Seguinte, Hi, Resto).
```

该示例完整文件还定义了 `escolher`、`permutar`、`seguro`、`sem_ataque`，最后 `consultar rainhas(6, Qs).`。六皇后共有四组解，第一组是 `Qs = [2, 4, 6, 1, 3, 5]`，最后一组是 `Qs = [5, 3, 1, 6, 4, 2]`。

**命令式程序（`示例/programa.irs`）** 展示递归阶乘、累加循环、`se/senão`、`dividir`、`aparar` 和文件读取。实际输出九行：

```text
Iris — programa de exemplo
fatorial(6) = 720
soma 1..10 = 55
ficheiro: 示例/dados.txt (14 caracteres)
linhas = 3
conteúdo:
alfa
beta
gama
```

从项目根目录运行才能按相对路径 `示例/dados.txt` 找到数据文件；也可以在 `eval` 中传入绝对路径。双击 `Iris.app` 时工作目录是对应的 `Contents/Resources`，其中同样有 `示例/dados.txt`，因此应用包里的示例 5 可直接执行。示例源码已内嵌，TUI 的 `exemplo N` 和浏览器里的示例目录不需要访问源文件；只有该示例自己的 `ler_ficheiro` 会在执行时按语言语义读取数据文件。

## 7. 练习

1. 给 `pai` 增加一条新事实，使 `ancestral(ada, Quem)` 多出一个解。
2. 写规则 `irmao(X, Y)`：若 `X` 与 `Y` 有同一位父亲且 `X` 不等于 `Y`，则二者是兄弟姐妹；用 `consultar` 检查回溯。
3. 用 `membro` 枚举 `[maçã, banana, pera]` 中的水果；再用 `comprimento` 求长度。
4. 写 `funcao soma_lista` 不容易，因为列表器在命令式中没有下标访问——改为写一个 `funcao somar_ate(n)`，用 `enquanto` 求 1 到 n 的和。
5. 写一个递归规则 `fatorial(0, 1). fatorial(N, F) ...`，查询 `fatorial(7, R)`。
6. 在命令式程序里故意写一个未声明的变量赋值，读懂行号与错误信息，再用 `seja` 修正。

提示：先在纸面上写清“哪些是事实、哪些是规则变量、哪些是命令式变量”。逻辑变量以大写字母或 `_` 开头，命令式变量则由 `seja` 用小写名字声明。
