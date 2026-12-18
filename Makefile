# Iris — construção nativa em C.
# O compilador C compila o próprio incorporador de recursos; não há scripts
# hospedeiros. Execute na raiz do repositório: make, make test, make test-keys,
# make test-pty, make app ou make clean.

CC ?= cc
CFLAGS ?= -std=c11 -O2 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic
FRAMEWORKS ?= -framework AppKit -framework Foundation -framework CoreGraphics -framework CoreText -framework CoreFoundation

LANG_SRC = 解释器/源码
BROWSER_SRC = 浏览器/源码
INCLUDES = -I$(LANG_SRC) -I$(BROWSER_SRC) -Ibuild

SOURCES = $(LANG_SRC)/main.c $(LANG_SRC)/util.c $(LANG_SRC)/lang.c \
	$(BROWSER_SRC)/tela.c $(BROWSER_SRC)/ui.c $(BROWSER_SRC)/gfx.c $(BROWSER_SRC)/browser.c
HEADERS = $(LANG_SRC)/iris.h $(BROWSER_SRC)/ui.h $(BROWSER_SRC)/gfx.h
RESOURCES = 浏览器/界面/terminal.tela \
	示例/family.irs 示例/lists.irs 示例/write.irs 示例/queens.irs 示例/programa.irs 示例/dados.txt
RESOURCE_HEADER = build/resources.h

.PHONY: all app test test-keys test-pty clean resources

all: iris app

$(RESOURCE_HEADER): 工具/embed.c $(RESOURCES)
	@mkdir -p build
	$(CC) $(CFLAGS) 工具/embed.c -o build/embed
	./build/embed $@ $(RESOURCES)

iris: $(RESOURCE_HEADER) $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(INCLUDES) $(SOURCES) $(FRAMEWORKS) -lm -o iris

# Pacote de aplicação macOS: duplo clique abre o browser gráfico nativo.
Iris.app/Contents/MacOS/iris-gui: iris 打包/Info.plist 示例/dados.txt
	@mkdir -p Iris.app/Contents/MacOS 'Iris.app/Contents/Resources/示例'
	cp iris Iris.app/Contents/MacOS/iris-gui
	cp 打包/Info.plist Iris.app/Contents/Info.plist
	cp 示例/dados.txt 'Iris.app/Contents/Resources/示例/dados.txt'
	touch $@

app: Iris.app/Contents/MacOS/iris-gui

test-keys: iris 测试/test_keys.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INCLUDES) 测试/test_keys.c $(BROWSER_SRC)/gfx.c $(LANG_SRC)/util.c $(FRAMEWORKS) -lm -o build/test_keys
	./build/test_keys

test-pty: iris 测试/test_pty.c
	@mkdir -p build
	$(CC) $(CFLAGS) 测试/test_pty.c -o build/test_pty -lutil
	./build/test_pty ./iris

test: iris 测试/test_iris.c
	@mkdir -p build
	$(CC) $(CFLAGS) -I$(LANG_SRC) 测试/test_iris.c $(LANG_SRC)/util.c -o build/test_iris
	./build/test_iris ./iris

resources: $(RESOURCE_HEADER)

clean:
	rm -rf build iris Iris.app
