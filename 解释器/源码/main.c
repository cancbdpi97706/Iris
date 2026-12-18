/* Iris em C: linha de comandos, servidor HTTP e ligação às interfaces. */
#include "iris.h"
#include "ui.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

static char *read_text_or_error(const char *path, char *err, size_t errlen) {
    char *data = NULL; size_t len = 0;
    if (!read_file_bytes(path, &data, &len, err, errlen)) return NULL;
    data[len] = '\0';
    return data;
}

/* ------------------------------------------------------------------ */
/* HTTP mínimo em texto simples                                       */
/* ------------------------------------------------------------------ */

static const char ROOT_TEXT[] =
    "Iris — browser de terminal\n"
    "Executa: ./iris ui\n"
    "Interface ANSI interativa; sem HTML, JavaScript, CSS, Canvas ou WebView.\n";

static bool send_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = send(fd, data, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += n; len -= (size_t)n;
    }
    return true;
}

static void http_response(int fd, const char *status, const char *ctype, const char *extra,
                          const char *body, size_t bodylen) {
    char header[1024];
    int n = snprintf(header, sizeof(header),
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s\r\n",
                     status, ctype, bodylen, extra ? extra : "");
    if (n < 0) return;
    size_t hlen = (size_t)n < sizeof(header) ? (size_t)n : sizeof(header) - 1;
    send_all(fd, header, hlen);
    if (bodylen > 0) send_all(fd, body, bodylen);
}

static void http_handle_client(int fd) {
    StrBuf req; sb_init(&req);
    char chunk[8192];
    char *header_end = NULL;
    for (;;) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        sb_append_n(&req, chunk, (size_t)n);
        header_end = req.data ? strstr(req.data, "\r\n\r\n") : NULL;
        if (header_end) break;
        if (req.len > 1024 * 1024) break;
    }
    if (!header_end) {
        http_response(fd, "400 Bad Request", "text/plain; charset=utf-8", "", "bad request", 11);
        sb_free(&req); return;
    }
    size_t header_len = (size_t)(header_end - req.data) + 4;
    char *hdr = (char *)malloc(header_len + 1);
    if (!hdr) { sb_free(&req); return; }
    memcpy(hdr, req.data, header_len); hdr[header_len] = '\0';
    char *save = NULL;
    char *line = strtok_r(hdr, "\r\n", &save);
    char *method = line ? strtok(line, " \t") : NULL;
    char *path = method ? strtok(NULL, " \t") : NULL;
    size_t content_length = 0;
    for (char *l = strtok_r(NULL, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save)) {
        if (strncasecmp(l, "Content-Length:", 15) == 0) {
            char *v = l + 15; while (*v == ' ' || *v == '\t') v++;
            content_length = (size_t)strtoull(v, NULL, 10);
        }
    }
    if (!method || !path) {
        http_response(fd, "400 Bad Request", "text/plain; charset=utf-8", "", "bad request", 11);
        free(hdr); sb_free(&req); return;
    }
    size_t have = req.len - header_len;
    while (have < content_length) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        sb_append_n(&req, chunk, (size_t)n);
        have += (size_t)n;
    }
    size_t take = content_length > 0 ? (content_length < have ? content_length : have) : have;
    char *body = (char *)malloc(take + 1);
    if (body) {
        memcpy(body, req.data + header_len, take); body[take] = '\0';
    }
    if (body) {
        if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
            http_response(fd, "200 OK", "text/plain; charset=utf-8", "", ROOT_TEXT, sizeof(ROOT_TEXT) - 1);
        } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/health") == 0) {
            http_response(fd, "200 OK", "text/plain; charset=utf-8", "", "ok", 2);
        } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/ui") == 0) {
            char *summary = ui_summary();
            http_response(fd, "200 OK", "text/plain; charset=utf-8", "", summary ? summary : "", summary ? strlen(summary) : 0);
            free(summary);
        } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/run") == 0) {
            char *out = NULL;
            int code = iris_execute(body, &out);
            const char *extra = code ? "X-Lang-Status: error\r\n" : "X-Lang-Status: ok\r\n";
            http_response(fd, "200 OK", "text/plain; charset=utf-8", extra, out ? out : "", out ? strlen(out) : 0);
            free(out);
        } else if (strcmp(method, "GET") == 0 && strcmp(path, "/favicon.ico") == 0) {
            http_response(fd, "204 No Content", "text/plain", "", "", 0);
        } else {
            http_response(fd, "404 Not Found", "text/plain; charset=utf-8", "", "not found", 9);
        }
        free(body);
    }
    free(hdr); sb_free(&req);
}

static int parse_port(const char *s, int *out) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) if (*p < '0' || *p > '9') return 0;
    errno = 0; char *end = NULL; long v = strtol(s, &end, 10);
    if (errno || !end || *end || v < 0 || v > 65535) return 0;
    *out = (int)v; return 1;
}

static int serve_http(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { fprintf(stderr, "Erro Iris: não é possível abrir a porta %d: %s\n", port, strerror(errno)); return 1; }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(0x7f000001u);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 16) != 0) {
        fprintf(stderr, "Erro Iris: não é possível abrir a porta %d: %s\n", port, strerror(errno));
        close(fd); return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    printf("http://127.0.0.1:%d/\n", port); fflush(stdout);
    for (;;) {
        int client = accept(fd, NULL, NULL);
        if (client < 0) { if (errno == EINTR) continue; break; }
        http_handle_client(client);
        close(client);
    }
    close(fd); return 0;
}

/* ------------------------------------------------------------------ */
/* Linha de comandos                                                   */
/* ------------------------------------------------------------------ */

static void usage(FILE *out) {
    fputs("Iris — linguagem de programação\n", out);
    fputs("utilização:\n", out);
    fputs("  iris                     browser de terminal interativo\n", out);
    fputs("  iris ui [--dump] [--width N] [--height N]\n", out);
    fputs("  iris ui --tela f.tela     usa outro documento da linguagem Tela\n", out);
    fputs("  iris tela f.tela          valida e resume um documento Tela\n", out);
    fputs("  iris browser             abre a janela do browser gráfico auto-desenhado\n", out);
    fputs("  iris render --out f.ppm  exporta um fotograma auto-desenhado (PPM binário)\n", out);
    fputs("  iris render --out f.ppm [--width N --height N] [--example N] [--keys TEXTO]\n", out);
    fputs("  iris run <ficheiro.irs>\n", out);
    fputs("  iris eval '<fonte>'\n", out);
    fputs("  iris serve [porta]      apenas /api/* (texto simples)\n", out);
}

static int positive_int(const char *s, int *out) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) if (*p < '0' || *p > '9') return 0;
    errno = 0; char *end = NULL; long v = strtol(s, &end, 10);
    if (errno || !end || *end || v <= 0 || v > 1000000) return 0;
    *out = (int)v; return 1;
}

static int run_source(const char *src) {
    char *out = NULL;
    int code = iris_execute(src, &out);
    if (out) fputs(out, stdout);
    free(out);
    return code;
}

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* O pacote Iris.app guarda os dados em Contents/Resources; ao ser aberto
   pelo Finder, o diretório de trabalho passa a ser esse, como no projeto. */
static void enter_app_resources(const char *argv0) {
    char exe[PATH_MAX];
    if (!realpath(argv0, exe)) return;
    char *slash = strrchr(exe, '/');
    if (!slash) return;
    *slash = '\0';
    char resources[PATH_MAX];
    if (snprintf(resources, sizeof(resources), "%s/../Resources", exe) >= (int)sizeof(resources)) return;
    if (chdir(resources) != 0) { /* sem recursos: mantém o cwd original */ }
}

int main(int argc, char **argv) {
    iris_utf8_init();
    if (argc == 1) {
        /* Lançado pelo Finder como Iris.app, abre a janela gráfica nativa;
           o executável iris (Terminal) entra na TUI ANSI. */
        if (strcmp(path_basename(argv[0]), "iris-gui") == 0) {
            enter_app_resources(argv[0]);
            return browser_command(0, NULL);
        }
        return tui_run(NULL);
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "ui") == 0) {
        bool dump = false; int width = 0, height = 0; const char *tela_path = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--dump") == 0) dump = true;
            else if (strcmp(argv[i], "--tela") == 0) {
                if (++i >= argc) { fputs("Iris: --tela precisa de um caminho\n", stderr); return 2; }
                tela_path = argv[i];
            } else if (strcmp(argv[i], "--width") == 0) {
                if (++i >= argc || !positive_int(argv[i], &width)) { fputs("Iris: --width precisa de um inteiro positivo\n", stderr); return 2; }
            } else if (strcmp(argv[i], "--height") == 0) {
                if (++i >= argc || !positive_int(argv[i], &height)) { fputs("Iris: --height precisa de um inteiro positivo\n", stderr); return 2; }
            } else {
                fprintf(stderr, "Iris: opção desconhecida '%s'\n", argv[i]); usage(stderr); return 2;
            }
        }
        char *tela_source = NULL;
        if (tela_path) {
            char err[256];
            tela_source = read_text_or_error(tela_path, err, sizeof(err));
            if (!tela_source) { fprintf(stderr, "Erro Iris: não é possível ler %s: %s\n", tela_path, err); return 2; }
        }
        int code = dump ? tui_dump(width, height, tela_source) : tui_run(tela_source);
        free(tela_source);
        return code;
    }
    if (strcmp(cmd, "tela") == 0) {
        if (argc < 3) { usage(stderr); return 2; }
        char err[256];
        char *src = read_text_or_error(argv[2], err, sizeof(err));
        if (!src) { fprintf(stderr, "Erro Iris: não é possível ler %s: %s\n", argv[2], err); return 1; }
        char *summary = NULL; TelaError te; memset(&te, 0, sizeof(te));
        if (!tela_summary(src, &summary, &te)) {
            fprintf(stderr, "Erro Tela [linha %d, coluna %d]: %s\n", te.line, te.column, te.msg);
            free(src); return 1;
        }
        fputs(summary, stdout);
        free(summary); free(src);
        return 0;
    }
    if (strcmp(cmd, "browser") == 0 || strcmp(cmd, "render") == 0)
        return browser_command(argc - 2, argv + 2);
    if (strcmp(cmd, "serve") == 0) {
        int port = 0;
        bool given = argc >= 3 && parse_port(argv[2], &port);
        if (!given) {
            const char *envp = getenv("IRIS_PORT");
            if (!parse_port(envp, &port)) port = 8109;
        }
        return serve_http(port);
    }
    if (strcmp(cmd, "run") == 0) {
        if (argc < 3) { usage(stderr); return 2; }
        char err[256];
        char *src = read_text_or_error(argv[2], err, sizeof(err));
        if (!src) { fprintf(stderr, "Erro Iris: não é possível ler %s: %s\n", argv[2], err); return 1; }
        int code = run_source(src);
        free(src);
        return code;
    }
    if (strcmp(cmd, "eval") == 0) {
        if (argc < 3) { usage(stderr); return 2; }
        return run_source(argv[2]);
    }
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "ajuda") == 0) {
        usage(stdout); return 0;
    }
    fprintf(stderr, "Iris: comando desconhecido '%s'\n", cmd);
    usage(stderr);
    return 2;
}
