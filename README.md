# Uptimed

API de monitoramento de disponibilidade (uptime) e latência escrita em **C (`gnu11`)**, sem frameworks web ou ORMs.

> **Status:** em desenvolvimento ativo (Semana 1/8 concluída — servidor TCP e HTTP/1.1 mínimo funcionando).

## Por que este projeto existe

Projeto de aprendizado em programação de sistemas para construir, do zero, uma API concorrente em C puro: sockets POSIX, parsing manual de HTTP/1.1, pool de threads com `pthreads`, persistência com SQLite (WAL) e alertas por webhook assinados com HMAC-SHA256.

## Stack

- **Linguagem:** C (`gnu11`), compilado com `-Wall -Wextra -Wpedantic -Wshadow`
- **Rede e concorrência:** POSIX sockets, `pthreads`, `<stdatomic.h>`
- **JSON:** [cJSON](https://github.com/DaveGamble/cJSON)
- **Banco de dados:** SQLite 3 (modo WAL, prepared statements)
- **Criptografia:** OpenSSL 3 (SHA-256 para API keys, HMAC-SHA256 para webhooks)

## Arquitetura planejada

```text
                     uptimed (1 processo, várias threads)

 cliente      +------------------------------------------------------------+
 (curl)   ----+  accept loop --> fila de conexões --> [threads HTTP]       |
              |                                           |                |
              |                          parser --> router --> auth --> rate limit
              |                                           |                |
              |                                           v                |
              |                                       handlers <---> SQLite|
              |                                                       ^    |
              |  scheduler (1 thread) --> fila de checks --> [threads de check]
              |                                  (DNS, connect, GET, latência)
              |                                           |                |
              |                  transição up/down -------+--> fila de webhooks
              |                                                    |       |
              +----------------------------------------------------|-------+
                                                                   v
                                                         [thread de webhook] --> POST --> destino
```

## Funcionalidades (escopo do MVP)

- [x] Servidor TCP com encerramento gracioso (`SIGINT`/`SIGTERM`) e porta via `UPTIMED_PORT`
- [ ] Parser HTTP/1.1 defensivo e roteador com parâmetros (`/monitors/:id`)
- [ ] CRUD de monitores com validação por campo e paginação
- [ ] Persistência em SQLite com migrações versionadas
- [ ] Checker HTTP periódico com detecção de queda/recuperação (`incidents`) e proteção contra SSRF
- [ ] Pool de threads, autenticação por API key e rate limiting (token bucket)
- [ ] Webhooks com assinatura HMAC-SHA256, `/status` público e `/metrics` (Prometheus)
- [ ] Testes unitários, testes de integração, CI e Containerfile (Podman)

## Como compilar e rodar (Fedora)

### Dependências

```bash
sudo dnf install gcc make sqlite-devel openssl-devel libasan libubsan libtsan
```

### Build e execução

```bash
# Modo debug (ASan + UBSan ligados por padrão)
make run

# Definir porta customizada
UPTIMED_PORT=9090 ./build/debug/uptimed

# Outros modos de build
make BUILD_TYPE=tsan     # ThreadSanitizer
make BUILD_TYPE=release  # Otimizado (-O2)
```

### Testando com curl

```bash
curl -i http://localhost:8080/
```

## Documentação

- [Documentação técnica](docs/uptimed-documentacao.md) — arquitetura, protocolo HTTP/1.1, schema SQLite, especificação da API e checklist de segurança.
- [Roteiro de 8 semanas](docs/uptimed-roteiro.md) — plano incremental de construção.

## Licença

MIT