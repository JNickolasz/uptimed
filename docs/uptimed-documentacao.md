# uptimed: Documentação técnica

> Guia de referência para construir uma API de monitoramento de uptime em **C**, sem framework.
> Complementa o `uptimed-roteiro.md` (o roteiro diz **quando**; esta doc diz **como e por quê**).
>
> **Sobre os trechos de código:** são *esqueletos e dicas*, não a solução pronta. Os `TODO` são
> a parte que vale a pena você escrever. O nome `uptimed` é provisório, renomeie à vontade.

## Sumário

1. [Visão geral](#1-visão-geral)
2. [Escopo](#2-escopo)
3. [Arquitetura](#3-arquitetura)
4. [Ambiente de desenvolvimento (Fedora)](#4-ambiente-de-desenvolvimento-fedora)
5. [Estrutura do projeto e build](#5-estrutura-do-projeto-e-build)
6. [Convenções de código em C](#6-convenções-de-código-em-c)
7. [HTTP/1.1 essencial](#7-http11-essencial)
8. [Servidor TCP](#8-servidor-tcp)
9. [Parser HTTP](#9-parser-http)
10. [Roteador](#10-roteador)
11. [JSON com cJSON](#11-json-com-cjson)
12. [Banco de dados (SQLite)](#12-banco-de-dados-sqlite)
13. [Especificação da API](#13-especificação-da-api)
14. [Autenticação](#14-autenticação)
15. [Rate limiting](#15-rate-limiting)
16. [Checker (cliente HTTP)](#16-checker-cliente-http)
17. [Scheduler e workers](#17-scheduler-e-workers)
18. [Pool de threads do servidor](#18-pool-de-threads-do-servidor)
19. [Webhooks](#19-webhooks)
20. [Uptime e incidentes](#20-uptime-e-incidentes)
21. [Métricas (Prometheus)](#21-métricas-prometheus)
22. [Logging](#22-logging)
23. [Configuração](#23-configuração)
24. [Testes e depuração](#24-testes-e-depuração)
25. [Checklist de segurança](#25-checklist-de-segurança)
26. [Containerização com Podman](#26-containerização-com-podman)
27. [Publicação (README, CI, release)](#27-publicação-readme-ci-release)
28. [Erros comuns e diagnóstico](#28-erros-comuns-e-diagnóstico)
29. [Referências](#29-referências)
30. [Glossário](#30-glossário)

---

## 1. Visão geral

**uptimed** é um serviço que monitora a disponibilidade de sites e APIs:

- Você cadastra **monitores** (uma URL, um intervalo, o status esperado).
- Um **scheduler** dispara **checks** periódicos (requisições HTTP) e registra sucesso/falha e latência.
- Quando um monitor falha vezes demais seguidas, abre-se um **incident** e dispara-se um **webhook**.
- A API expõe histórico, percentual de uptime, uma **status page** pública em JSON e **métricas** no formato Prometheus.

**Stack:** C (`gnu11`), POSIX (sockets, pthreads), cJSON (vendorizada), SQLite, OpenSSL.
**Sem:** frameworks web, ORMs, bibliotecas de HTTP, pools de threads prontos.

### Termos usados

| Termo | Significado |
|---|---|
| Monitor | Configuração de uma checagem (URL, intervalo, timeout, status esperado) |
| Check | Resultado de uma execução de checagem (sucesso/falha, latência, status HTTP) |
| Incident | Período em que um monitor esteve `down` (início e fim) |
| Webhook | URL que recebe um POST quando um monitor cai ou se recupera |
| API key | Credencial que identifica o dono dos recursos |

---

## 2. Escopo

### MVP
- CRUD de monitores
- Checagens periódicas HTTP (`GET`/`HEAD`) via `http://`
- Histórico de checks, uptime (24h/7d/30d) e incidents
- Autenticação por API key + rate limiting
- Webhooks com assinatura HMAC
- `/status` público e `/metrics`
- Servidor concorrente (thread pool)

### Extras (se sobrar tempo)
- HTTPS no checker e nos webhooks (OpenSSL)
- Página HTML simples consumindo `/status`
- `Connection: keep-alive` e/ou `epoll`
- Checagem de conteúdo (corpo contém uma string) e de expiração de certificado
- Persistência das entregas de webhook

### Fora do escopo
- Contas de usuário com senha, front-end elaborado, HTTP/2, cluster/alta disponibilidade, redirecionamentos automáticos

---

## 3. Arquitetura

```
                     uptimed (1 processo, várias threads)

 cliente      +------------------------------------------------------------+
 (curl,       |  accept loop --> fila de conexoes --> [threads HTTP]       |
  Insomnia) --+                                           |                |
              |                          parser --> router --> auth --> rate limit
              |                                           |                |
              |                                           v                |
              |                                       handlers <---> SQLite|
              |                                                       ^    |
              |  scheduler (1 thread) --> fila de checks --> [threads de check]
              |                                  (DNS, connect, GET, latencia)
              |                                           |                |
              |                  transicao up/down -------+--> fila de webhooks
              |                                                    |       |
              +----------------------------------------------------|-------+
                                                                   v
                                                         [thread de webhook] --> POST --> destino
```

### Fluxo de uma request
1. `accept()` devolve um `client_fd`, que entra numa fila.
2. Uma thread HTTP retira o fd, lê a request (com timeout e limites) e faz o parse.
3. O roteador encontra o handler; o middleware aplica autenticação e rate limit.
4. O handler fala com o SQLite, monta o JSON e a resposta.
5. A resposta é enviada, a conexão é fechada (`Connection: close` no início).

### Fluxo de um check
1. O scheduler busca monitores vencidos (`next_check_at <= agora`), atualiza `next_check_at` e enfileira.
2. Uma thread de check resolve o DNS, conecta, envia `GET`, lê a *status line* e mede a latência.
3. O resultado vai para a tabela `checks`; a máquina de estados decide se houve transição.
4. Transição → abre/fecha `incident` e enfileira um webhook.

### Decisões de design (registre-as no README)
- **Um processo, várias threads:** mais simples de depurar que múltiplos processos; mostra concorrência de verdade.
- **SQLite:** zero configuração, ótimo para este volume. Modo WAL permite leitura concorrente.
- **`Connection: close`:** simplifica o primeiro ciclo. Keep-alive fica como extra.
- **Tempo:** epoch UTC (inteiro) no banco; ISO 8601 UTC (`2026-12-10T14:30:00Z`) na API.
- **Erros:** sempre JSON, sempre no mesmo formato.

---

## 4. Ambiente de desenvolvimento (Fedora)

```bash
# compilador, make, debug e libs
sudo dnf install gcc make gdb valgrind sqlite sqlite-devel openssl-devel \
                 libasan libubsan libtsan curl bear httpd-tools nmap-ncat strace
```

- **`libasan`, `libubsan`, `libtsan`:** no Fedora os runtimes dos sanitizers vêm em pacotes separados. Sem eles, o link com `-fsanitize=...` falha.
- **`httpd-tools`:** traz o `ab` (ApacheBench). Para o `wrk`, tente `dnf search wrk`; se não houver, compile a partir do repositório do projeto.
- **`bear`:** gera o `compile_commands.json` (`bear -- make`) para o `clangd` dar autocompletar e diagnósticos no editor.
- **`ncat`** (pacote `nmap-ncat`): útil para ver requests cruas e simular um receptor de webhook.
- **Fish shell:** a sintaxe de variáveis difere do Bash. Para rodar com variável de ambiente: `env UPTIMED_PORT=8080 ./build/uptimed`. Escreva os scripts do projeto em Bash (`#!/usr/bin/env bash`), não em Fish.
- **Podman:** veja a seção 26.
- **SELinux/firewall:** na porta 8080 em `localhost` não deve dar problema. Se for expor na rede local, ajuste o `firewalld`.

### cJSON
Copie `cJSON.c` e `cJSON.h` do repositório oficial para `third_party/cJSON/` e anote a versão no README. Use uma versão com `cJSON_ParseWithLength` (≥ 1.7.13).

---

## 5. Estrutura do projeto e build

```
uptimed/
├── Makefile
├── README.md
├── LICENSE
├── Containerfile
├── .github/workflows/ci.yml
├── docs/                     # diagramas, decisões de design
├── scripts/
│   ├── integration.sh        # testes de integração com curl
│   └── fuzz_parser.sh
├── src/
│   ├── main.c                # config, init, signals, start/stop
│   ├── config.c/.h           # variáveis de ambiente
│   ├── log.c/.h
│   ├── server.c/.h           # socket de escuta, accept loop, pool de conexões
│   ├── http.c/.h             # parser de request, construtor de response
│   ├── router.c/.h
│   ├── json_util.c/.h        # helpers sobre cJSON
│   ├── db.c/.h               # conexão, migrações, helpers
│   ├── repo_monitors.c/.h    # queries de monitores
│   ├── repo_checks.c/.h
│   ├── auth.c/.h             # api keys, hash
│   ├── ratelimit.c/.h
│   ├── checker.c/.h          # cliente HTTP
│   ├── scheduler.c/.h
│   ├── webhook.c/.h
│   ├── metrics.c/.h
│   ├── queue.c/.h            # fila thread-safe genérica
│   └── handlers/             # um arquivo por grupo de endpoints
├── third_party/cJSON/
└── tests/
    ├── test_http.c
    ├── test_router.c
    └── test_validation.c
```

### Makefile (esqueleto)

> As linhas de receita do Make **precisam começar com TAB**, não com espaços.

```make
CC      ?= gcc
CFLAGS  += -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow
INCLUDES = -Isrc -Ithird_party/cJSON
LDLIBS   = -lsqlite3 -lssl -lcrypto -lpthread -lm

BUILD_TYPE ?= debug
ifeq ($(BUILD_TYPE),debug)
  CFLAGS += -g -O0 -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(BUILD_TYPE),tsan)
  CFLAGS += -g -O1 -fsanitize=thread
else
  CFLAGS += -O2 -DNDEBUG
endif

BUILD := build/$(BUILD_TYPE)
SRC   := $(wildcard src/*.c src/handlers/*.c) third_party/cJSON/cJSON.c
OBJ   := $(SRC:%.c=$(BUILD)/%.o)

all: $(BUILD)/uptimed

$(BUILD)/uptimed: $(OBJ)
	$(CC) $(CFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

-include $(OBJ:.o=.d)

run: all
	./$(BUILD)/uptimed

clean:
	rm -rf build

.PHONY: all run clean
```

- `ASan/UBSan` (`debug`) **não** combinam com `TSan` (`tsan`): rode separado: `make BUILD_TYPE=tsan`.
- Adicione um alvo `test` que compila e roda os binários de `tests/` (cada teste com seu `main`).
- Dica: crie o alvo `release` com `BUILD_TYPE=release` para os benchmarks (sanitizers distorcem a performance).

---

## 6. Convenções de código em C

**Erros**
- Toda função que pode falhar retorna um código (0 = ok, negativo = erro) ou `NULL`. **Confira o retorno** de `read`, `send`, `malloc`, `snprintf`, funções do SQLite etc.
- Defina um `enum` de erros do seu domínio em vez de espalhar números mágicos.

**Memória**
- Para cada `malloc`, saiba quem libera. Documente em comentário: "o chamador libera" / "a struct é dona".
- Padrão `x_new()` / `x_free()` para cada tipo com recursos. `x_free(NULL)` deve ser seguro.
- Depois de liberar um ponteiro de longa vida, atribua `NULL`.

**Strings e buffers**
- Proibidos: `gets`, `strcpy`, `strcat`, `sprintf`. Use `snprintf` e confira se houve truncamento (`n >= sizeof buf`).
- `strncpy` **não** garante `\0` no final. Prefira uma função sua `copy_str(dst, cap, src)`.
- Use `size_t` para tamanhos e cuidado com mistura de signed/unsigned (`ssize_t` do `recv`).
- Dados vindos da rede **não** são strings C. Trate-os como `(ptr, len)` até validar.

**Thread safety:** funções a evitar nas threads e suas alternativas

| Evite | Use |
|---|---|
| `strtok` | `strtok_r` ou parsing manual |
| `localtime`, `gmtime` | `localtime_r`, `gmtime_r` |
| `inet_ntoa` | `inet_ntop` |
| `strerror` | `strerror_r` (atenção: há duas variantes; no glibc com `_GNU_SOURCE` retorna `char *`) |
| `rand`, `srand` | `getrandom()` / `/dev/urandom` (segredos) |
| variáveis globais mutáveis | estado dentro de structs + mutex, ou `<stdatomic.h>` |

**Estilo:** formate com `clang-format` (opcional), nomes em `snake_case`, prefixo por módulo (`http_`, `db_`, `router_`), `static` para tudo que não precisa ser exportado.

---

## 7. HTTP/1.1 essencial

### Request

```
POST /monitors HTTP/1.1\r\n
Host: localhost:8080\r\n
Authorization: Bearer upt_abc123...\r\n
Content-Type: application/json\r\n
Content-Length: 52\r\n
\r\n
{"name":"Meu site","url":"http://example.com/"}
```

- Linhas terminam em **`\r\n`** (CRLF). Uma linha vazia separa headers do corpo.
- O tamanho do corpo vem de `Content-Length`. Sem ele (e sem `chunked`), não há corpo.
- Nomes de header são **case-insensitive** (`content-length` = `Content-Length`).
- Em HTTP/1.1, o header `Host` é obrigatório.

### Response

```
HTTP/1.1 201 Created\r\n
Content-Type: application/json\r\n
Content-Length: 123\r\n
Connection: close\r\n
\r\n
{...}
```

### Status codes usados

| Código | Quando |
|---|---|
| 200 OK | Leitura/atualização com sucesso |
| 201 Created | Recurso criado (inclua `Location` se quiser) |
| 204 No Content | `DELETE` bem-sucedido (sem corpo) |
| 400 Bad Request | Request malformada ou JSON inválido |
| 401 Unauthorized | Sem chave ou chave inválida (inclua `WWW-Authenticate: Bearer`) |
| 404 Not Found | Rota ou recurso inexistente (ou de outro dono) |
| 405 Method Not Allowed | Método errado para a rota (inclua `Allow`) |
| 408 Request Timeout | Cliente demorou demais para enviar a request |
| 411 Length Required | `POST`/`PUT` sem `Content-Length` |
| 413 Content Too Large | Corpo maior que o limite |
| 414 URI Too Long | Caminho maior que o limite |
| 422 Unprocessable Content | JSON válido, mas campos inválidos |
| 429 Too Many Requests | Rate limit (inclua `Retry-After`) |
| 431 Request Header Fields Too Large | Headers grandes demais |
| 500 Internal Server Error | Bug ou falha inesperada (nunca vaze detalhes internos) |
| 501 Not Implemented | `Transfer-Encoding: chunked` e afins |
| 503 Service Unavailable | Servidor sobrecarregado (fila cheia) |

---

## 8. Servidor TCP

### Chamadas e ordem

| Passo | Chamada | Observação |
|---|---|---|
| 1 | `socket(AF_INET, SOCK_STREAM, 0)` | Cria o socket TCP |
| 2 | `setsockopt(SO_REUSEADDR)` | Evita "Address already in use" ao reiniciar |
| 3 | `bind()` | `sockaddr_in` com `htons(porta)` e `htonl(INADDR_ANY)` |
| 4 | `listen(fd, backlog)` | `backlog` ~128 |
| 5 | `accept()` | Retorna um novo fd por cliente |
| 6 | `recv()` / `send()` | Podem transferir **menos** bytes que o pedido |
| 7 | `close()` | Sempre feche o fd do cliente, inclusive nos caminhos de erro |

### Esqueleto

```c
int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
/* TODO: setsockopt(SO_REUSEADDR) */
struct sockaddr_in addr = {0};
addr.sin_family      = AF_INET;
addr.sin_addr.s_addr = htonl(INADDR_ANY);   /* depois: use 127.0.0.1 em dev */
addr.sin_port        = htons(port);
/* TODO: bind, listen, checar erros */

while (!g_shutdown) {
    int cfd = accept(listen_fd, NULL, NULL);
    if (cfd < 0) { /* TODO: EINTR? shutdown? */ continue; }
    /* TODO: timeouts do socket; entregar o cfd para a fila de conexões */
}
```

### Leitura da request
Objetivo: acumular bytes até achar `\r\n\r\n`, depois ler o corpo conforme `Content-Length`.

```c
/* TODO: buffer fixo (ex.: 16 KB headers + corpo até o limite) */
ssize_t n = recv(fd, buf + len, cap - len, 0);
if (n == 0)  { /* cliente fechou a conexão */ }
if (n < 0)   { if (errno == EINTR) { /* tentar de novo */ }
               else if (errno == EAGAIN || errno == EWOULDBLOCK) { /* timeout -> 408 */ }
               else { /* erro real */ } }
```

- Procure `\r\n\r\n` na área acumulada (`memmem` do glibc ajuda). Se o buffer encher antes: 431.
- Pode haver bytes do corpo já no buffer logo depois dos headers. Aproveite-os.
- Defina timeouts de socket: `setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv)` (e `SO_SNDTIMEO`). Isso protege contra clientes lentos (*slowloris*).

### Escrita
`send` pode enviar menos do que pediu: faça um laço até enviar tudo (trate `EINTR`).

```c
static int send_all(int fd, const char *p, size_t n) {
    /* TODO: loop com send(fd, p, n, MSG_NOSIGNAL); EINTR; avançar p e diminuir n */
}
```

`MSG_NOSIGNAL` evita que um `send` para um cliente que já foi embora mate o processo com `SIGPIPE`. Como alternativa/reforço: `signal(SIGPIPE, SIG_IGN)`.

### Encerramento gracioso
```c
static volatile sig_atomic_t g_shutdown = 0;
static void on_signal(int sig) { (void)sig; g_shutdown = 1; }
/* sigaction(SIGINT/SIGTERM, ...) SEM SA_RESTART, para o accept() ser interrompido */
```
No shutdown: pare de aceitar, sinalize as filas, dê `join` nas threads, feche o banco.

---

## 9. Parser HTTP

### Estruturas sugeridas

```c
#define HTTP_MAX_HEADERS      32
#define HTTP_MAX_PATH        256
#define HTTP_MAX_BODY      65536

typedef struct { char name[64]; char value[256]; } http_header_t;

typedef struct {
    char          method[8];
    char          path[HTTP_MAX_PATH];
    char          query[512];
    http_header_t headers[HTTP_MAX_HEADERS];
    size_t        header_count;
    char         *body;        /* não terminado em '\0' */
    size_t        body_len;
} http_request_t;

typedef enum { PARSE_OK, PARSE_BAD_REQUEST, PARSE_HEADERS_TOO_LARGE,
               PARSE_URI_TOO_LONG, PARSE_BODY_TOO_LARGE, PARSE_NOT_IMPLEMENTED } parse_result_t;
```

### Algoritmo
1. Achar o fim da primeira linha (`\r\n`). Separar em 3 tokens por espaço: método, alvo, versão.
2. Validar: método conhecido, versão `HTTP/1.1` (ou `1.0`), tamanhos dentro dos limites.
3. No alvo, separar em `?`: antes é o `path`, depois a `query`.
4. Para cada linha de header até a linha vazia: separar em `:`; *trim* do valor; guardar (respeitando o limite de headers).
5. Se houver `Transfer-Encoding`, responda 501. Se houver `Content-Length`, valide (somente dígitos, sem overflow, ≤ limite) com `strtoul`/`strtoull` conferindo `errno` e `endptr`.
6. Garanta que o corpo recebido tem exatamente `Content-Length` bytes; senão continue lendo (ou 408/400).

### Helpers
- `const char *http_header(const http_request_t *r, const char *name)` com `strcasecmp` (`<strings.h>`).
- `bool http_query_param(const http_request_t *r, const char *key, char *out, size_t cap)`. Decodifique `%XX` se quiser ir além do MVP.
- `void res_json(http_response_t *res, int status, cJSON *body)` e `res_error(res, status, code, message)`.

### Casos para os testes unitários
- Request mínima válida; com query; com vários headers; com corpo.
- Sem `\r\n\r\n`; método ausente; versão inválida; header sem `:`.
- `Content-Length` negativo, gigante, não numérico; duplicado.
- Caminho com 10 000 caracteres; 100 headers; bytes nulos no meio.

---

## 10. Roteador

```c
typedef struct {
    char   keys[4][32];     /* nomes dos parâmetros, ex.: "id" */
    char   vals[4][64];     /* valores capturados */
    size_t count;
} route_params_t;

typedef void (*handler_fn)(app_ctx_t *ctx, const http_request_t *req,
                           route_params_t *params, http_response_t *res);

typedef struct {
    const char *method;       /* "GET" */
    const char *pattern;      /* "/monitors/:id/checks" */
    handler_fn  handler;
    bool        needs_auth;
} route_t;
```

### Casamento
- Quebre `pattern` e `path` em segmentos por `/`. Mesmo número de segmentos? Cada segmento literal igual? Segmentos `:nome` capturam o valor.
- Roteamento em duas passagens: se **nenhuma** rota casa o caminho → 404. Se alguma casa o caminho mas **nenhuma** o método → 405 com `Allow: ...` listando os métodos possíveis.
- Valide parâmetros numéricos (`:id`) com `strtoll` antes de usar. Valor inválido → 404 (ou 400).
- Guarde o **padrão** da rota que casou (ex.: `/monitors/:id`) para usar como label nas métricas e nos logs (evita explosão de cardinalidade).

---

## 11. JSON com cJSON

### Leitura
```c
cJSON *root = cJSON_ParseWithLength(req->body, req->body_len);  /* corpo NÃO tem '\0' */
if (!root || !cJSON_IsObject(root)) { /* 400 invalid_json */ }

const cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "name");
if (!cJSON_IsString(name) || name->valuestring == NULL) { /* erro de campo "name" */ }

/* números: cJSON_IsNumber(x) -> x->valuedouble (valueint satura); confira inteiro e faixa */
cJSON_Delete(root);   /* libera a árvore inteira */
```

### Escrita
```c
cJSON *o = cJSON_CreateObject();
cJSON_AddNumberToObject(o, "id", id);
cJSON_AddStringToObject(o, "name", name);
cJSON_AddBoolToObject(o, "enabled", enabled);
cJSON_AddNullToObject(o, "error");
char *txt = cJSON_PrintUnformatted(o);   /* malloc: libere com cJSON_free(txt) */
cJSON_Delete(o);
```
Para listas: `cJSON_CreateArray()` + `cJSON_AddItemToArray(arr, item)`; para encaixar: `cJSON_AddItemToObject(o, "data", arr)`.

### Validação
Crie uma função de validação por recurso que **acumule erros por campo** em vez de parar no primeiro:

```json
{
  "error": {
    "code": "validation_error",
    "message": "Corpo inválido.",
    "details": [
      {"field": "url", "message": "deve começar com http:// ou https://"},
      {"field": "interval_seconds", "message": "deve estar entre 30 e 86400"}
    ]
  }
}
```

### Regras de validação do monitor

| Campo | Regra | Padrão |
|---|---|---|
| `name` | string, 1 a 100 chars | obrigatório |
| `url` | `http://` ou `https://`, ≤ 2048, host presente | obrigatório |
| `method` | `GET` ou `HEAD` | `GET` |
| `interval_seconds` | inteiro, 30 a 86400 (configurável em dev) | 60 |
| `timeout_ms` | inteiro, 500 a 30000, menor que o intervalo | 5000 |
| `expected_status` | inteiro, 100 a 599 | 200 |
| `failure_threshold` | inteiro, 1 a 10 | 3 |
| `enabled` | bool | `true` |
| `public` | bool | `false` |

No `PUT`, valide os mesmos campos (substituição completa) ou aceite parcial (decida e documente: `PATCH` seria o método mais correto para parcial).

---

## 12. Banco de dados (SQLite)

### PRAGMAs (por conexão)
```sql
PRAGMA foreign_keys = ON;      -- vem DESLIGADO por padrão e vale só para a conexão
PRAGMA journal_mode = WAL;     -- leitores não bloqueiam o escritor
PRAGMA synchronous = NORMAL;   -- bom equilíbrio com WAL
PRAGMA busy_timeout = 5000;    -- espera até 5 s em vez de falhar com SQLITE_BUSY
```
Também é possível usar `sqlite3_busy_timeout(db, 5000)` em C.

### Schema (versão 1)

```sql
CREATE TABLE schema_version (version INTEGER NOT NULL);

CREATE TABLE api_keys (
  id          INTEGER PRIMARY KEY,
  name        TEXT    NOT NULL,
  key_hash    TEXT    NOT NULL UNIQUE,      -- SHA-256 em hex; a chave em si nunca é guardada
  created_at  INTEGER NOT NULL,
  revoked_at  INTEGER
);

CREATE TABLE monitors (
  id                    INTEGER PRIMARY KEY,
  owner_key_id          INTEGER NOT NULL REFERENCES api_keys(id) ON DELETE CASCADE,
  name                  TEXT    NOT NULL,
  url                   TEXT    NOT NULL,
  method                TEXT    NOT NULL DEFAULT 'GET',
  interval_seconds      INTEGER NOT NULL DEFAULT 60,
  timeout_ms            INTEGER NOT NULL DEFAULT 5000,
  expected_status       INTEGER NOT NULL DEFAULT 200,
  failure_threshold     INTEGER NOT NULL DEFAULT 3,
  enabled               INTEGER NOT NULL DEFAULT 1,
  public                INTEGER NOT NULL DEFAULT 0,
  state                 TEXT    NOT NULL DEFAULT 'unknown',   -- unknown | up | down
  consecutive_failures  INTEGER NOT NULL DEFAULT 0,
  next_check_at         INTEGER NOT NULL,
  last_checked_at       INTEGER,
  created_at            INTEGER NOT NULL
);
CREATE INDEX idx_monitors_due ON monitors(enabled, next_check_at);

CREATE TABLE checks (
  id          INTEGER PRIMARY KEY,
  monitor_id  INTEGER NOT NULL REFERENCES monitors(id) ON DELETE CASCADE,
  checked_at  INTEGER NOT NULL,
  success     INTEGER NOT NULL,
  status_code INTEGER,
  latency_ms  INTEGER,
  error       TEXT
);
CREATE INDEX idx_checks_monitor_time ON checks(monitor_id, checked_at DESC);

CREATE TABLE incidents (
  id          INTEGER PRIMARY KEY,
  monitor_id  INTEGER NOT NULL REFERENCES monitors(id) ON DELETE CASCADE,
  started_at  INTEGER NOT NULL,
  resolved_at INTEGER
);
CREATE INDEX idx_incidents_monitor ON incidents(monitor_id, started_at DESC);

CREATE TABLE webhooks (
  id            INTEGER PRIMARY KEY,
  owner_key_id  INTEGER NOT NULL REFERENCES api_keys(id) ON DELETE CASCADE,
  url           TEXT    NOT NULL,
  secret        TEXT    NOT NULL,           -- precisa ser recuperável para assinar (HMAC)
  created_at    INTEGER NOT NULL
);
```

### Ciclo de uma query em C

```c
sqlite3_stmt *st = NULL;
int rc = sqlite3_prepare_v2(db, "SELECT id, name FROM monitors WHERE owner_key_id = ?1 LIMIT ?2 OFFSET ?3",
                            -1, &st, NULL);
/* TODO: conferir rc */
sqlite3_bind_int64(st, 1, owner_id);       /* parâmetros começam em 1 */
sqlite3_bind_int(st, 2, limit);
sqlite3_bind_int(st, 3, offset);

while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    sqlite3_int64 id = sqlite3_column_int64(st, 0);        /* colunas começam em 0 */
    const unsigned char *name = sqlite3_column_text(st, 1); /* só vale até o próximo step/finalize: copie! */
}
/* rc deve ser SQLITE_DONE; qualquer outra coisa é erro: sqlite3_errmsg(db) */
sqlite3_finalize(st);
```

Pontos importantes:
- **Nunca** monte SQL concatenando strings do usuário. Sempre `?` + `bind`. Para texto: `sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT)`.
- `sqlite3_column_text` pode retornar `NULL` (coluna `NULL`). Trate.
- Depois de `INSERT`, `sqlite3_last_insert_rowid(db)` dá o id gerado.
- Para scripts de migração sem parâmetros, `sqlite3_exec` serve.

### Migrações
Mantenha um array de scripts (`migrations[]`). Ao iniciar (na `main`, **antes** de criar qualquer thread worker): abra uma conexão inicial, ative `PRAGMA journal_mode = WAL;`, leia `schema_version`, aplique em transação (`BEGIN; ...; COMMIT;`) os scripts com versão maior e atualize a versão. Nunca edite uma migração já publicada; crie uma nova.

### Concorrência
O SQLite do Fedora é compilado em modo *serialized*, então uma conexão pode ser compartilhada, mas fica gargalada e exige cuidado. Abordagem recomendada:
- **Bootstrap single-thread:** rode migrações e configure `WAL` uma única vez na `main` antes de subir os pools de threads (evita corrida e `SQLITE_BUSY` na inicialização).
- **Uma conexão por thread** nos workers (abra ao iniciar a thread; lembre de aplicar `PRAGMA foreign_keys = ON;`, `PRAGMA synchronous = NORMAL;` e `busy_timeout` em cada uma).
- Escritas curtas e dentro de transações; `busy_timeout` ligado.
- Uma conexão **nunca** deve atravessar threads sem proteção.

### Consultas úteis

```sql
-- monitores vencidos (scheduler)
SELECT id FROM monitors WHERE enabled = 1 AND next_check_at <= ?1 ORDER BY next_check_at LIMIT ?2;

-- uptime em uma janela (COALESCE porque SUM de zero linhas é NULL)
SELECT COUNT(*) AS total,
       COALESCE(SUM(success), 0) AS ok,
       AVG(latency_ms) AS avg_latency
FROM checks WHERE monitor_id = ?1 AND checked_at >= ?2;

-- retenção: apagar histórico antigo
DELETE FROM checks WHERE checked_at < ?1;
```

---

## 13. Especificação da API

### Convenções
- Base: `http://localhost:8080`. Corpo e resposta em JSON UTF-8 (`Content-Type: application/json`).
- Autenticação: `Authorization: Bearer <api_key>` (exceto rotas públicas).
- Timestamps: ISO 8601 UTC (`2026-12-10T14:30:00Z`).
- Listas: `?limit=50&offset=0` (máx. `limit` = 200). Resposta: `{"data":[...],"limit":50,"offset":0,"total":123}`.
- Erros: sempre `{"error":{"code":"...","message":"...","details":[...]}}`.

### Códigos de erro (campo `error.code`)
`invalid_json`, `validation_error`, `unauthorized`, `not_found`, `method_not_allowed`, `rate_limited`, `payload_too_large`, `request_timeout`, `internal_error`.

### Resumo dos endpoints

| Método | Caminho | Auth | Descrição |
|---|---|---|---|
| GET | `/health` | não | Liveness |
| GET | `/status` | não | Status page (monitores `public`) |
| GET | `/metrics` | opcional | Métricas Prometheus |
| POST | `/monitors` | sim | Criar monitor |
| GET | `/monitors` | sim | Listar monitores |
| GET | `/monitors/:id` | sim | Detalhar |
| PUT | `/monitors/:id` | sim | Atualizar |
| DELETE | `/monitors/:id` | sim | Remover |
| GET | `/monitors/:id/checks` | sim | Histórico de checks |
| GET | `/monitors/:id/uptime` | sim | Uptime e latência |
| GET | `/monitors/:id/incidents` | sim | Incidents |
| POST | `/monitors/:id/check` | sim | *(extra)* checar agora |
| POST | `/webhooks` | sim | Criar webhook |
| GET | `/webhooks` | sim | Listar webhooks |
| DELETE | `/webhooks/:id` | sim | Remover webhook |

### Objetos

**Monitor**
```json
{
  "id": 1,
  "name": "Meu site",
  "url": "http://127.0.0.1:9000/",
  "method": "GET",
  "interval_seconds": 60,
  "timeout_ms": 5000,
  "expected_status": 200,
  "failure_threshold": 3,
  "enabled": true,
  "public": false,
  "state": "up",
  "last_checked_at": "2026-12-10T14:30:00Z",
  "created_at": "2026-12-10T14:00:00Z"
}
```

**Check**
```json
{
  "id": 981,
  "checked_at": "2026-12-10T14:30:00Z",
  "success": true,
  "status_code": 200,
  "latency_ms": 87,
  "error": null
}
```
`error` assume: `dns_error`, `connection_refused`, `connect_timeout`, `read_timeout`, `unexpected_status`, `invalid_response`, `blocked_target`.

### Exemplos

**Criar monitor**
```bash
curl -i -X POST http://localhost:8080/monitors \
  -H "Authorization: Bearer $KEY" -H "Content-Type: application/json" \
  -d '{"name":"Meu site","url":"http://127.0.0.1:9000/","interval_seconds":30}'
```
→ `201 Created` com o objeto Monitor.

**Erro de validação**
```json
HTTP/1.1 422 Unprocessable Content
{"error":{"code":"validation_error","message":"Corpo inválido.",
 "details":[{"field":"url","message":"deve começar com http:// ou https://"}]}}
```

**Uptime**
```json
GET /monitors/1/uptime
{
  "monitor_id": 1,
  "windows": {
    "24h": {"uptime_percent": 99.93, "checks": 2880, "failures": 2, "avg_latency_ms": 91},
    "7d":  {"uptime_percent": 99.81, "checks": 20160, "failures": 38, "avg_latency_ms": 95},
    "30d": {"uptime_percent": 99.90, "checks": 86400, "failures": 86, "avg_latency_ms": 93}
  }
}
```
Se não houver checks na janela, devolva `uptime_percent: null` (não 100).

**Status page pública**
```json
GET /status
{
  "generated_at": "2026-12-10T14:31:00Z",
  "overall": "operational",
  "monitors": [
    {"name": "Meu site", "state": "up", "uptime_24h": 99.93, "last_checked_at": "2026-12-10T14:30:00Z"}
  ],
  "recent_incidents": [
    {"monitor": "Meu site", "started_at": "2026-12-09T03:10:00Z", "resolved_at": "2026-12-09T03:18:00Z"}
  ]
}
```
`overall`: `operational` (todos up), `degraded` (algum unknown), `outage` (algum down). Não exponha URLs, IDs internos nem dados de dono na rota pública.

**Criar webhook**
```json
POST /webhooks   {"url":"http://127.0.0.1:9001/hook"}
201 → {"id":1,"url":"http://127.0.0.1:9001/hook","secret":"whsec_3f9a...","created_at":"..."}
```
O `secret` só aparece nesta resposta.

---

## 14. Autenticação

### Modelo
- API keys geradas pelo servidor, associadas a um dono (`api_keys.id`). Cada recurso guarda `owner_key_id`.
- Formato sugerido: `upt_` + 64 caracteres hexadecimais (32 bytes aleatórios).
- A chave aparece **uma única vez**, na criação. No banco, só o **SHA-256** em hex.

### Criação via CLI
```bash
./build/release/uptimed keys create --name "meu-notebook"
# imprime: upt_3a9f...   (guarde, não será mostrada de novo)
```

### Geração e hash
- **Aleatoriedade:** `getrandom(buf, 32, 0)` (`<sys/random.h>`) ou ler `/dev/urandom`. Nunca `rand()`.
- **Hash:** `EVP_Digest(data, len, md, &md_len, EVP_sha256(), NULL)` (`<openssl/evp.h>`). Converta os 32 bytes para hex.
- **Por que SHA-256 e não bcrypt/argon2?** A chave já tem 256 bits de entropia, então não há o que "forçar por tentativa". Hash lento é para **senhas de humanos**.
- **Comparação:** compare hashes com `CRYPTO_memcmp` (tempo constante). Como você busca no banco pelo hash (`WHERE key_hash = ?`), a comparação direta de strings acontece no SQLite; o risco prático é baixo, mas conheça o conceito.

### Fluxo por request
1. Ler `Authorization`; exigir o prefixo `Bearer `.
2. Calcular o hash e buscar em `api_keys` (ignorar `revoked_at IS NOT NULL`).
3. Falhou → 401 com `WWW-Authenticate: Bearer`. Funcionou → guardar `owner_key_id` no contexto da request.
4. **Autorização:** toda query de recurso filtra por `owner_key_id`. Recurso de outro dono → **404** (não confirme que existe).
5. **Nunca** logue a chave; logue só os 4 primeiros caracteres do hash ou o `owner_key_id`.

---

## 15. Rate limiting

**Token bucket por chave** (em memória, protegido por mutex):

```
capacidade C = 60 tokens, reposição r = 1 token/s
a cada request:
    agora = tempo monotônico
    tokens = min(C, tokens + (agora - ultimo) * r)
    ultimo = agora
    se tokens >= 1: tokens -= 1 → permitir
    senão: negar → 429, Retry-After = ceil((1 - tokens) / r)
```

- Estrutura: tabela hash simples ou array por `owner_key_id`. Limite o tamanho (evite crescer sem fim com chaves inválidas).
- Aplique **também** um limite por IP para as rotas públicas (`/status`, `/health`), que não têm chave.
- Responda: `429`, header `Retry-After: <segundos>`, erro `rate_limited`.
- Use `clock_gettime(CLOCK_MONOTONIC)`: o relógio de parede pode andar para trás.
- Um bucket por chave é estado compartilhado: lock curto, sem I/O dentro do lock.

---

## 16. Checker (cliente HTTP)

### Passo a passo

1. **Parse da URL:** `esquema://host[:porta]/caminho[?query]`. Esquema `http` (porta 80 padrão) ou `https` (443, extra). Rejeite credenciais embutidas (`user:pass@`).
2. **Resolver:** `getaddrinfo(host, porta, &hints, &res)` com `hints.ai_socktype = SOCK_STREAM`. Percorra os resultados (IPv4/IPv6). Erro → `dns_error`.
3. **Checagem SSRF** (veja abaixo) em **cada endereço resolvido**, antes de conectar.
4. **Conectar com timeout:** coloque o socket em modo não bloqueante (`fcntl O_NONBLOCK`), `connect()` retorna `EINPROGRESS`, espere com `poll(POLLOUT, timeout)`, depois confira `getsockopt(SO_ERROR)`. Timeout → `connect_timeout`; `ECONNREFUSED` → `connection_refused`.
5. **Voltar a bloqueante** e defina `SO_RCVTIMEO`/`SO_SNDTIMEO` (ou mantenha `poll` em cada leitura) para o tempo restante do `timeout_ms`.
6. **Enviar:**
   ```
   GET /caminho HTTP/1.1\r\n
   Host: host[:porta]\r\n
   User-Agent: uptimed/0.1\r\n
   Accept: */*\r\n
   Connection: close\r\n
   \r\n
   ```
7. **Ler** só o necessário: até o fim da *status line* (e, se quiser, dos headers), com um limite (ex.: 16 KB). Parse de `HTTP/1.1 200 OK` → código 200. Resposta ilegível → `invalid_response`; sem dados no prazo → `read_timeout`.
8. **Latência:** `CLOCK_MONOTONIC` antes do `connect` e depois de receber a *status line*; converta para ms.
9. **Resultado:** `success = (status_code == expected_status)`. Se não, `unexpected_status`.
10. Feche o socket em **todos** os caminhos.

### Resultado do check
```c
typedef struct {
    bool   success;
    int    status_code;     /* 0 se não houve resposta */
    int    latency_ms;
    char   error[32];       /* "" se sucesso */
} check_result_t;
```

### Redirecionamentos
No MVP, **não siga** redirecionamentos: um `301` é o status que o servidor devolveu. O usuário pode definir `expected_status: 301`. Seguir redirecionamentos exigiria reaplicar a checagem SSRF a cada salto.

### SSRF (Server-Side Request Forgery)
O usuário escolhe a URL que **o seu servidor** vai acessar. Sem proteção, alguém cadastra `http://127.0.0.1:...` ou `http://169.254.169.254/` (metadados de nuvem) e usa o uptimed para sondar a rede interna.

- Bloqueie, após resolver o DNS, endereços: `127.0.0.0/8`, `10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `169.254.0.0/16`, `0.0.0.0/8`, `::1`, `::`, `fc00::/7`, `fe80::/10`.
- **Atenção a IPv4 mapeado em IPv6:** ao validar um endereço `AF_INET6`, cheque `IN6_IS_ADDR_V4MAPPED(&addr6->sin6_addr)`. Se for verdadeiro, extraia os últimos 4 bytes e aplique a validação de IPv4 — senão endereços como `::ffff:127.0.0.1` ou `::ffff:169.254.169.254` burlam o filtro IPv6.
- **Conecte no IP que você validou**, não resolva de novo (evita *DNS rebinding*).
- Em desenvolvimento você precisa checar `127.0.0.1`: libere com `UPTIMED_ALLOW_PRIVATE_TARGETS=1` e deixe **desligado por padrão**.
- Aplique a mesma proteção aos **webhooks**.

### HTTPS (extra)
```
SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
SSL_CTX_set_default_verify_paths(ctx);       /* usa os CAs do sistema */
SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
SSL *ssl = SSL_new(ctx);  SSL_set_fd(ssl, fd);
SSL_set_tlsext_host_name(ssl, host);         /* SNI: obrigatório para a maioria dos sites */
SSL_set1_host(ssl, host);                    /* valida o nome no certificado */
SSL_connect(ssl);   /* depois SSL_write/SSL_read no lugar de send/recv */
```
Confira cada retorno e trate o timeout. Com isso você também pode medir os dias até a expiração do certificado (`SSL_get1_peer_certificate`, `X509_get0_notAfter`).

---

## 17. Scheduler e workers

### Componentes
- **1 thread scheduler:** a cada ~1 s consulta os monitores vencidos e enfileira jobs.
- **Fila de jobs** thread-safe (`queue.c`): buffer circular + mutex + duas condvars (`not_empty`, `not_full`).
- **N threads de check** (`UPTIMED_CHECK_WORKERS`, padrão 4): retiram `monitor_id`, carregam a config do banco, executam o check, gravam o resultado.

### Evitando duplicidade
Ao enfileirar um monitor, **primeiro** atualize `next_check_at = agora + interval_seconds` (na mesma transação do `SELECT`). Assim, se o check demorar mais que o intervalo, o scheduler não enfileira o mesmo monitor de novo. Para casos extremos, mantenha um conjunto "em execução" em memória.

Adicione um pequeno *jitter* aleatório ao agendar para não disparar todos os checks no mesmo segundo.

### Máquina de estados
```
estados: unknown, up, down

ao receber resultado de um check:
    se sucesso:
        consecutive_failures = 0
        se estado == down:  fechar incident (resolved_at = agora); emitir "monitor.recovered"
        estado = up
    senão:
        consecutive_failures += 1
        se consecutive_failures >= failure_threshold e estado != down:
            estado = down; abrir incident (started_at = agora); emitir "monitor.down"
```
- Primeiro check com sucesso (estado `unknown` → `up`): **sem** evento.
- Persista `state`, `consecutive_failures` e `last_checked_at` no mesmo `UPDATE` (e o `INSERT` do check) dentro de **uma transação**.
- `failure_threshold` evita *flapping*: uma falha isolada não gera alerta.

### Shutdown
Sinalize as filas (`closed = true` + `broadcast`), deixe os workers terminarem o job atual, faça `join`.

---

## 18. Pool de threads do servidor

```c
typedef struct {
    int             fds[QUEUE_CAP];
    size_t          head, tail, count;
    pthread_mutex_t mu;
    pthread_cond_t  not_empty, not_full;
    bool            closed;
} conn_queue_t;

/* push (accept loop): lock; se count == CAP -> política: bloquear OU responder 503 e fechar; unlock + signal */
/* pop  (worker):      lock; while (count == 0 && !closed) cond_wait(not_empty); retirar; unlock */
```

Pontos de atenção:
- **Sempre** use `while` (não `if`) ao redor do `pthread_cond_wait`: *spurious wakeups* existem.
- **Não faça I/O com o mutex travado.** Trave, mexa na estrutura, destrave.
- Fila cheia: escolha uma política e documente (sugestão: responder `503 Service Unavailable` imediatamente e fechar; assim o servidor degrada de forma controlada).
- Número de workers: comece com 8 e meça. Mais threads não é sempre melhor.
- Cada thread tem sua **conexão SQLite**.
- Se mais tarde quiser escalar, estude `epoll` + sockets não bloqueantes: é um projeto à parte e ótimo extra.

---

## 19. Webhooks

### Eventos
`monitor.down` e `monitor.recovered`.

### Requisição enviada
```
POST /caminho-do-destino HTTP/1.1
Host: ...
Content-Type: application/json
User-Agent: uptimed/0.1
X-Uptimed-Event: monitor.down
X-Uptimed-Signature: sha256=<hex>
Content-Length: ...
Connection: close
```
```json
{
  "event": "monitor.down",
  "sent_at": "2026-12-10T14:35:00Z",
  "monitor": {"id": 1, "name": "Meu site", "url": "http://127.0.0.1:9000/"},
  "incident": {"id": 7, "started_at": "2026-12-10T14:34:00Z", "resolved_at": null}
}
```

### Assinatura
`signature = HMAC-SHA256(chave = secret, mensagem = corpo exato enviado)`, em hex, com o prefixo `sha256=`. O receptor refaz a conta e compara. No OpenSSL 3.x (padrão no Fedora atual), a função legada `HMAC()` de `<openssl/hmac.h>` é marcada como *deprecated* e gera warning com `-Wall -Wextra`; prefira `EVP_Q_mac(NULL, "HMAC", NULL, "SHA256", key, key_len, data, data_len, out, sizeof(out), &out_len)` de `<openssl/evp.h>` (confira `man 3 EVP_Q_mac` / `man 3 EVP_MAC`).

### Entrega
- Uma thread de webhook consome uma fila de eventos e faz o `POST` com o mesmo cliente HTTP do checker (com TLS no extra).
- Timeout de 5 s. Sucesso = qualquer `2xx`.
- **Retries** com backoff: tentativas em +5 s, +30 s, +5 min; depois descarte e registre em log. Para sobreviver a reinícios, persista as entregas numa tabela `webhook_deliveries` (extra).
- Aplique a proteção SSRF às URLs dos webhooks (cadastro e envio).
- Entrega é *at least once*: o receptor deve tolerar duplicatas (use `incident.id` + `event` como chave de idempotência e documente isso).
- Para testar: `ncat -l 9001` mostra o POST bruto; compare a assinatura com um script que reproduz o HMAC (`openssl dgst -sha256 -hmac "$SECRET"`).

---

## 20. Uptime e incidentes

**Percentual (por contagem de checks):**
```
uptime_percent = 100 * (checks com sucesso) / (total de checks na janela)
```
Janelas: `agora - 24h`, `7d`, `30d` (compare com `checked_at`). Sem checks → `null`.

**Variação (mais precisa, extra):** por tempo — soma a duração dos incidents que intersectam a janela e calcula `1 - downtime/duração_da_janela`.

**Latência:** `AVG(latency_ms)` apenas dos checks com sucesso, na mesma janela. Se quiser percentis (p95), busque os valores ordenados e pegue a posição `ceil(0.95 * n)`.

**Incidents:** `GET /monitors/:id/incidents` lista do mais recente para o mais antigo, com `duration_seconds` calculada (`resolved_at - started_at`, ou até agora se aberto).

**Retenção:** rode uma limpeza periódica (ex.: 1x por hora) apagando `checks` mais antigos que `UPTIMED_RETENTION_DAYS` (padrão 90).

---

## 21. Métricas (Prometheus)

### Formato de texto
```
# HELP uptimed_http_requests_total Total de requests HTTP.
# TYPE uptimed_http_requests_total counter
uptimed_http_requests_total{method="GET",route="/monitors/:id",status="200"} 1523
# HELP uptimed_monitor_up 1 se o monitor está up, 0 se down.
# TYPE uptimed_monitor_up gauge
uptimed_monitor_up{monitor_id="1"} 1
```
Resposta com `Content-Type: text/plain; version=0.0.4; charset=utf-8`.

### Métricas sugeridas

| Nome | Tipo | Labels |
|---|---|---|
| `uptimed_http_requests_total` | counter | `method`, `route`, `status` |
| `uptimed_http_request_duration_ms_sum` / `_count` | counter | `route` |
| `uptimed_checks_total` | counter | `result` (`success`/`failure`) |
| `uptimed_monitor_up` | gauge | `monitor_id` |
| `uptimed_monitor_latency_ms` | gauge | `monitor_id` |
| `uptimed_webhook_deliveries_total` | counter | `result` |
| `uptimed_conn_queue_length` | gauge | n/a |

### Implementação
- Contadores globais com **`<stdatomic.h>`** (`atomic_fetch_add`) evitam mutex.
- Use o **padrão da rota** (`/monitors/:id`) como label, nunca o caminho real (`/monitors/42`): senão a cardinalidade explode.
- Para `monitor_id`, leia do banco na hora da coleta (gauge) em vez de guardar em memória.
- Proteja `/metrics` com um token opcional (`UPTIMED_METRICS_TOKEN`).

---

## 22. Logging

- Escreva em **stderr**, uma linha por evento, formato `chave=valor`:
  ```
  2026-12-10T14:30:00Z level=info msg="request" method=GET route=/health status=200 dur_ms=1 owner=3
  ```
- Níveis: `debug`, `info`, `warn`, `error` (`UPTIMED_LOG_LEVEL`).
- Timestamps com `gmtime_r` + `strftime`. Cuidado com a thread safety da própria função de log (use um mutex ou um único `write()` por linha).
- **Nunca** logue chaves, secrets ou corpos de request completos.
- Registre por request: método, rota (padrão), status, duração, dono. Em erros 5xx, o motivo interno vai para o log, **não** para o cliente.

---

## 23. Configuração

Tudo por variáveis de ambiente, com padrões sensatos.

| Variável | Padrão | Descrição |
|---|---|---|
| `UPTIMED_PORT` | `8080` | Porta HTTP |
| `UPTIMED_BIND` | `127.0.0.1` | Endereço de escuta |
| `UPTIMED_DB_PATH` | `./uptimed.db` | Caminho do SQLite |
| `UPTIMED_HTTP_WORKERS` | `8` | Threads HTTP |
| `UPTIMED_CHECK_WORKERS` | `4` | Threads de check |
| `UPTIMED_MIN_INTERVAL` | `30` | Intervalo mínimo (segundos); em dev use `5` |
| `UPTIMED_ALLOW_PRIVATE_TARGETS` | `0` | `1` libera alvos em IPs privados (só dev) |
| `UPTIMED_RATE_CAPACITY` / `UPTIMED_RATE_REFILL` | `60` / `1` | Token bucket |
| `UPTIMED_RETENTION_DAYS` | `90` | Retenção de checks |
| `UPTIMED_METRICS_TOKEN` | vazio | Se definido, `/metrics` exige `Bearer` |
| `UPTIMED_LOG_LEVEL` | `info` | `debug`/`info`/`warn`/`error` |

Leia com `getenv`, valide (faixas, números) e **falhe cedo** com mensagem clara se algo estiver inválido.

---

## 24. Testes e depuração

### Testes unitários
Sem framework: um arquivo por módulo, um `main` com uma macro de assert:

```c
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FALHOU %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)
```
Foque em: parser HTTP, roteador, validação de monitor, token bucket, parser de URL, cálculo de uptime, máquina de estados (funções puras são fáceis de testar: **escreva-as assim**).

### Testes de integração (`scripts/integration.sh`)
Em Bash: sobe o servidor com um banco temporário, cria uma chave, executa `curl` e confere status/JSON (use `jq` se quiser). Cenários: CRUD, 401/404/405/422/429, isolamento entre chaves, monitor `up` → `down` → `up` com um alvo `python3 -m http.server`.

### Ferramentas

| Ferramenta | Para quê |
|---|---|
| **ASan/UBSan** (`BUILD_TYPE=debug`) | Estouro de buffer, use-after-free, leaks, overflow de inteiros |
| **TSan** (`BUILD_TYPE=tsan`) | Data races e problemas de lock |
| **Valgrind** (`valgrind --leak-check=full`) | Leaks e leituras não inicializadas (use num build sem ASan) |
| **gdb** (`gdb --args ./build/debug/uptimed`) | Breakpoints, backtrace de crashes (`bt`), `thread apply all bt` |
| **strace** (`strace -f -e trace=network`) | Ver as chamadas de sistema (ótimo para entender sockets) |
| **ss** (`ss -ltnp`) | Quem está ouvindo em qual porta |
| **curl -v / -i** | Ver a conversa HTTP |
| **ncat** | Enviar bytes crus: `printf 'GET / HTTP/1.1\r\nHost: x\r\n\r\n' \| ncat localhost 8080` |
| **tcpdump/Wireshark** | Ver os pacotes na interface `lo` |
| **wrk / ab** | Carga: `wrk -t2 -c50 -d15s http://127.0.0.1:8080/health` |
| **Insomnia** | Exploração manual da API |

### Carga e benchmark
- Use o build `release` (sem sanitizers) e anote: CPU/RAM da máquina, comando, número de conexões, resultado (req/s, latência média e p99, erros).
- Faça o teste em `/health` (só HTTP) e em `GET /monitors` (HTTP + SQLite) para ver o custo do banco.

### Fuzz simples do parser
Um script que gera N requests aleatórias/malformadas (tamanhos variados, bytes aleatórios, headers truncados) e envia ao servidor, conferindo que ele **nunca** cai (e responde 4xx). Exercício extra: compile só o parser com `-fsanitize=fuzzer` (clang) ou use o AFL++.

---

## 25. Checklist de segurança

- [ ] Todos os `recv`/`send`/`read`/`write` conferidos; nenhum buffer sem limite
- [ ] Limites: tamanho de headers, de corpo, de URI, nº de headers, conexões simultâneas
- [ ] Timeouts de socket em leitura e escrita (anti-slowloris)
- [ ] `Content-Length` validado (dígitos, overflow, limite)
- [ ] SQL **somente** com prepared statements
- [ ] Chaves: aleatoriedade segura, só o hash no banco, nunca em log
- [ ] Toda query de recurso filtra por `owner_key_id`; recurso alheio → 404
- [ ] SSRF: IPs privados bloqueados (após o DNS), sem redirects, webhooks incluídos
- [ ] Rate limit por chave e por IP em rotas públicas
- [ ] Erros 5xx não vazam detalhes internos
- [ ] Sem `strcpy`/`sprintf`/`gets`; `snprintf` com checagem de truncamento
- [ ] Sem funções não thread-safe em threads
- [ ] Sem segredos no repositório (`.gitignore` do `*.db`); chaves de exemplo falsas no README
- [ ] Escuta em `127.0.0.1` por padrão
- [ ] Compilação com `-Wall -Wextra` limpa; ASan/UBSan/TSan limpos
- [ ] Container roda sem privilégios (extra)

---

## 26. Containerização com Podman

`Containerfile` (build em duas etapas):

```dockerfile
FROM docker.io/library/debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential libsqlite3-dev libssl-dev ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN make BUILD_TYPE=release

FROM docker.io/library/debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      libsqlite3-0 libssl3 ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/release/uptimed /usr/local/bin/uptimed
ENV UPTIMED_DB_PATH=/data/uptimed.db UPTIMED_BIND=0.0.0.0
VOLUME /data
EXPOSE 8080
CMD ["uptimed"]
```

```bash
podman build -t uptimed -f Containerfile .
podman run --rm -p 8080:8080 -v uptimed-data:/data:Z uptimed
podman run --rm -v uptimed-data:/data:Z uptimed uptimed keys create --name "container"
```

- `:Z` ajusta o rótulo SELinux do volume (relevante no Fedora).
- Dentro do container, `UPTIMED_BIND=0.0.0.0` é necessário para a porta publicada funcionar.
- Endurecimento (extra): usuário não root (ajustando permissões do volume), sistema de arquivos somente leitura, `HEALTHCHECK` batendo em `/health`.

---

## 27. Publicação (README, CI, release)

### Estrutura do README
1. **Título + uma linha** do que é + badges (CI, licença).
2. **Por que existe:** projeto de aprendizado, sem frameworks, em C.
3. **Funcionalidades** (lista curta) e **screenshot/GIF** do terminal.
4. **Arquitetura:** o diagrama da seção 3 e 3 a 5 decisões de design.
5. **Como rodar:** dependências, `make`, criar chave, subir, primeiro `curl`.
6. **Exemplos de uso** (criar monitor, ver uptime, webhook).
7. **Referência da API:** tabela de endpoints (link para este documento em `docs/`).
8. **Testes e benchmarks:** como rodar + tabela de resultados com a máquina usada.
9. **Segurança:** o que foi tratado e o que **não** foi (seja honesto).
10. **Limitações e próximos passos.**
11. **Licença.**

### CI (`.github/workflows/ci.yml`)
```yaml
name: ci
on: [push, pull_request]
jobs:
  build-test:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - run: sudo apt-get update && sudo apt-get install -y libsqlite3-dev libssl-dev
      - run: make test
```
Adicione um segundo job com `BUILD_TYPE=tsan` se os testes forem estáveis.

### Release
- Versionamento: `v0.1.0`. Tag: `git tag -a v0.1.0 -m "primeira versão" && git push --tags`.
- Crie a release no GitHub com um resumo e as limitações conhecidas.
- Mantenha um `CHANGELOG.md` curto.

---

## 28. Erros comuns e diagnóstico

| Sintoma | Causa provável |
|---|---|
| `bind: Address already in use` | Falta `SO_REUSEADDR` ou outro processo na porta (`ss -ltnp`) |
| `curl: (52) Empty reply from server` | Você fechou a conexão sem enviar resposta (ou crashou no handler) |
| `curl` fica pendurado | `Content-Length` maior que o corpo enviado, ou faltou o `\r\n\r\n` |
| `curl: (18) transfer closed with outstanding read data` | `Content-Length` maior que o corpo real |
| Resposta cortada/lixo no final | `Content-Length` menor que o corpo real, ou `send` parcial não tratado |
| O servidor morre ao desconectar o cliente | `SIGPIPE` não tratado |
| Crash raro e aleatório | Data race (rode TSan) ou buffer overflow (ASan) |
| `SQLITE_BUSY` / `database is locked` | Transações longas, falta de `busy_timeout` ou `finalize` esquecido |
| `foreign key` não é respeitada | `PRAGMA foreign_keys=ON` ausente nessa conexão |
| Dado do SQLite "muda sozinho" | Guardou o ponteiro de `sqlite3_column_text` depois do `step`/`finalize` |
| Mesmo monitor checado 2x | `next_check_at` atualizado depois do enfileiramento |
| Monitor local sempre `blocked_target` | Falta `UPTIMED_ALLOW_PRIVATE_TARGETS=1` em dev |
| Link falha com `-fsanitize` | Faltam `libasan`/`libubsan`/`libtsan` no Fedora |
| `undefined reference to getaddrinfo`/`clock_gettime` | Use `-std=gnu11` (não `c11` puro) |
| Deadlock | Ordem de locks inconsistente; `gdb` + `thread apply all bt` |

---

## 29. Referências

**HTTP e rede**
- RFC 9110 (semântica do HTTP) e RFC 9112 (HTTP/1.1): `rfc-editor.org`
- *Beej's Guide to Network Programming* (gratuito, online)
- *Computer Systems: A Programmer's Perspective* (CS:APP), capítulos de programação de rede e concorrência (inclui um servidor web minimalista)
- *The Linux Programming Interface* (Michael Kerrisk), sockets, threads, sinais
- `man 2 socket`, `man 2 poll`, `man 3 getaddrinfo`, `man 7 tcp`, `man 7 signal`, `man 3 pthread_cond_wait`

**Bibliotecas**
- cJSON: repositório `DaveGamble/cJSON` no GitHub (README com exemplos)
- SQLite C API: `sqlite.org/c3ref/intro.html`, `sqlite.org/wal.html`, `sqlite.org/threadsafe.html`
- OpenSSL: `man 3 EVP_DigestInit`, `man 3 EVP_Q_mac` (OpenSSL 3.x, substitui `HMAC`), `man 7 ssl`; wiki do OpenSSL (exemplos de cliente TLS)
- Formato de exposição do Prometheus: documentação oficial em `prometheus.io`

**Segurança**
- OWASP: SSRF Prevention Cheat Sheet, REST Security Cheat Sheet
- CERT C Coding Standard (boas práticas para C seguro)

**Ferramentas**
- Documentação do AddressSanitizer/ThreadSanitizer (GCC/Clang), `man valgrind`, `wrk` e `ab`

---

## 30. Glossário

| Termo | Significado |
|---|---|
| **ASan / UBSan / TSan** | Sanitizers do compilador: memória, comportamento indefinido e data races |
| **Backlog** | Tamanho da fila de conexões pendentes em `listen` |
| **Backoff** | Aumentar o intervalo entre tentativas de reenvio |
| **Condvar** | Variável de condição: uma thread dorme até outra sinalizar |
| **CRLF** | `\r\n`, o fim de linha do HTTP |
| **Data race** | Duas threads acessam o mesmo dado sem sincronização e ao menos uma escreve |
| **Flapping** | Alternar rapidamente entre up e down |
| **HMAC** | Código de autenticação de mensagem com chave secreta |
| **Idempotência** | Repetir a operação não muda o resultado além da primeira vez |
| **Prepared statement** | SQL pré-compilado com parâmetros, sem risco de injection |
| **SNI** | Extensão do TLS que informa o nome do host (necessária para HTTPS moderno) |
| **SSRF** | Fazer o servidor acessar destinos que o atacante escolhe |
| **Token bucket** | Algoritmo de rate limit baseado em um "balde" de tokens que se repõe |
| **WAL** | Write-Ahead Logging, modo do SQLite com melhor concorrência |
