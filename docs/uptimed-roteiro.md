# Roteiro: uptimed (API de monitoramento de uptime em C, sem framework)

> Plano de 8 semanas para construir, documentar e publicar o projeto durante as férias.
> Este arquivo diz **o que fazer e em que ordem**. O **como** está em `uptimed-documentacao.md`.

---

## 0. Como usar este roteiro

- **Ritmo assumido:** ~15 a 20 h por semana (2 a 3 h por dia, 6 dias). Se tiver mais tempo, avance mais rápido; se tiver menos, veja a seção "Se atrasar" no final.
- **Regra do jogo:** nenhum framework. Libs permitidas: **cJSON** (JSON), **SQLite** (banco) e **OpenSSL** (hash, HMAC e, depois, TLS).
- **Toda semana termina com algo que roda** e pode ser testado com `curl` ou Insomnia. Nada de "ficou 80% pronto".
- **Commits pequenos e diários**, com mensagens claras. O histórico do GitHub vira parte do portfólio.
- **README desde o dia 1**, mesmo que só com três linhas. Vá completando a cada semana.
- **Marque os checkboxes** (`- [ ]` → `- [x]`). Se usar o Obsidian, eles funcionam direto.
- **Travou?** Leia a seção correspondente da documentação, tente por uns 30 a 45 minutos e depois me mande: o trecho de código, o erro e o que você já tentou. Peça dicas em vez da solução pronta, se quiser preservar o aprendizado.

## Visão geral das semanas

| Semana | Tema | Entrega que roda |
|---|---|---|
| 0 | Preparação | Repo, Makefile, ambiente funcionando |
| 1 | Sockets e HTTP mínimo | `curl localhost:8080` recebe resposta |
| 2 | Parser HTTP + roteador | `/health`, 404, 405, 400 corretos |
| 3 | JSON + CRUD em memória | Endpoints de `/monitors` funcionando |
| 4 | SQLite | Dados persistem entre reinícios |
| 5 | Checker + scheduler | Monitores sendo checados sozinhos |
| 6 | Concorrência + auth + rate limit | Carga com `wrk` sem crash, 401/429 |
| 7 | Webhooks, uptime, status page, métricas | Alerta de queda chegando no webhook |
| 8 | Qualidade e publicação | Release v0.1.0 + posts |

## Definição de "pronto" do projeto

- [x] Todos os endpoints do MVP descritos na documentação funcionam
- [ ] Dados persistem em SQLite
- [ ] Checagens periódicas rodam em background com threads
- [ ] Autenticação por API key + rate limiting
- [ ] Webhook de alerta com assinatura HMAC
- [ ] `/metrics` no formato Prometheus
- [ ] Sem vazamentos (ASan/Valgrind) e sem data races (TSan) nos fluxos principais
- [ ] Testes (unitários + script de integração) rodando com `make test`
- [ ] Benchmark documentado no README
- [ ] README completo, CI no GitHub Actions, release v0.1.0
- [ ] Pelo menos 3 posts no LinkedIn publicados

---

## Semana 0: Preparação (1 a 2 dias)

**Objetivo:** ambiente pronto e repositório no ar antes de escrever a primeira linha do servidor.

- [ ] Instalar dependências (comandos na documentação, seção 4)
- [ ] Criar o repositório `uptimed` no GitHub (licença MIT, `.gitignore` com `build/` e `*.db`)
- [ ] Criar a estrutura de pastas (documentação, seção 5)
- [ ] Escrever o `Makefile` com os alvos `all`, `run`, `test`, `clean` e `BUILD_TYPE=debug|release|tsan`
- [ ] Compilar um `main.c` com "olá" usando `-Wall -Wextra` e os sanitizers
- [ ] Configurar o `clangd` no editor (opcional, mas ajuda muito): `bear -- make`
- [ ] Criar o README com: nome, descrição de uma linha, "status: em construção"

**Ler/estudar (leve):**
- Beej's Guide to Network Programming (capítulos sobre system calls e client-server)
- `man 2 socket`, `man 2 bind`, `man 2 listen`, `man 2 accept`

**Pronto quando:** `make && ./build/uptimed` compila sem warnings e roda.

---

## Semana 1: Sockets e HTTP mínimo

**Objetivo:** um servidor TCP que aceita conexões, lê a request e devolve uma resposta HTTP fixa.

**Tarefas**
- [ ] Criar o socket de escuta (`socket`, `setsockopt(SO_REUSEADDR)`, `bind`, `listen`)
- [ ] Loop de `accept` (uma conexão por vez, por enquanto)
- [ ] Ler da conexão até encontrar `\r\n\r\n` (fim dos headers), com limite de tamanho
- [ ] Imprimir a request crua no terminal para ver como o `curl` e o navegador falam HTTP
- [ ] Escrever `send_all()` que lida com envio parcial e `EINTR`
- [ ] Responder `HTTP/1.1 200 OK` com `Content-Length` e `Connection: close`
- [ ] Ignorar `SIGPIPE` (ou usar `MSG_NOSIGNAL`)
- [ ] Encerramento gracioso com `SIGINT`/`SIGTERM`
- [ ] Configurar porta por variável de ambiente (`UPTIMED_PORT`)

**Conceitos para dominar**
- TCP é um *stream* de bytes: um `recv` não é "uma request"
- `htons`/`htonl` e ordem de bytes
- Leituras e escritas parciais
- Estados de socket (`TIME_WAIT` explica o "Address already in use")

**Pronto quando**
- `curl -i http://localhost:8080/` mostra `200 OK` e o corpo esperado
- `Ctrl+C` encerra limpo (sem leaks no ASan)
- Você consegue explicar, com suas palavras, o que `bind`, `listen` e `accept` fazem

**Armadilhas comuns**
- Assumir que um único `recv` traz a request inteira
- Esquecer o `\r\n` (e usar só `\n`) nos headers da resposta
- `Content-Length` diferente do tamanho real do corpo (o `curl` fica pendurado ou reclama)

**Post sugerido:** "Meu primeiro servidor HTTP em C: o que aprendi escrevendo `socket()`, `bind()` e `accept()` na mão"

---

## Semana 2: Parser HTTP + roteador

**Objetivo:** transformar bytes em uma estrutura `http_request_t`, rotear para handlers e responder com status corretos.

**Tarefas**
- [ ] Parser da *request line* (`MÉTODO CAMINHO VERSÃO`)
- [ ] Parser de headers (nome case-insensitive, valor sem espaços nas pontas)
- [ ] Separar `path` e `query string` (`?limit=10&offset=0`)
- [ ] Ler o corpo usando `Content-Length` (e rejeitar `Transfer-Encoding: chunked` com 501)
- [ ] Limites e respostas de erro: 414 (URI longa), 431 (headers grandes), 413 (corpo grande), 408 (timeout de leitura), 400 (malformada)
- [ ] Construtor de resposta (status, headers, corpo) e helpers `res_json()` / `res_error()`
- [ ] Roteador com parâmetros de caminho (`/monitors/:id`)
- [ ] 404 para rota desconhecida e 405 (com header `Allow`) para método errado
- [ ] Handler `GET /health`
- [ ] **Testes unitários do parser** com entradas válidas e inválidas (um mini framework de asserts de 10 linhas)

**Conceitos**
- Formato exato do HTTP/1.1 (RFC 9112) e semântica de métodos/status (RFC 9110)
- Parsing defensivo: nunca confie no tamanho que o cliente diz
- Por que `strtok` não serve aqui (e o que usar no lugar)

**Pronto quando**
- `GET /health` → 200; `GET /nada` → 404; `DELETE /health` → 405 com `Allow: GET`
- `curl -d '{"a":1}' localhost:8080/echo` (rota de teste) devolve exatamente o corpo enviado
- Request malformada (teste com `printf '...' | nc localhost 8080`) retorna 400 sem derrubar o servidor

**Armadilhas comuns**
- Buffer overflow ao copiar headers (use sempre tamanho máximo)
- Comparar nomes de header com `strcmp` em vez de `strcasecmp`
- Não tratar o corpo que já chegou junto com os headers no primeiro `recv`

**Post sugerido:** "Como o HTTP realmente é por baixo: parseando requests em C (e o que acontece quando o cliente mente no Content-Length)"

---

## Semana 3: JSON + CRUD em memória

**Objetivo:** API de monitores funcionando de ponta a ponta, ainda sem banco.

**Tarefas**
- [ ] Copiar o cJSON para `third_party/cJSON/`
- [ ] Helpers: ler string/número/bool de um objeto cJSON com validação de tipo
- [ ] Validação do corpo de `POST /monitors` com erro **por campo** (422)
- [ ] Padronizar o formato de erro (`{"error":{"code":...,"message":...,"details":[...]}}`)
- [ ] Armazenamento em memória (array dinâmico) com IDs incrementais
- [ ] `POST`, `GET` (lista), `GET /:id`, `PUT /:id`, `DELETE /:id`
- [ ] Paginação com `limit` e `offset` (máx. 200)
- [ ] Serialização de monitor para JSON (timestamps ISO 8601 UTC)
- [ ] Testes unitários da validação

**Conceitos**
- Ownership de memória: quem aloca, quem libera (`cJSON_Delete`, `cJSON_free`)
- Validação de entrada como fronteira de segurança
- `cJSON_ParseWithLength`, porque o corpo da request **não é terminado em `\0`**

**Pronto quando**
- Todos os endpoints de `/monitors` funcionam via Insomnia
- Corpo inválido gera 400 (`invalid_json`) ou 422 (`validation_error`) com mensagem útil
- Rodar 1000 requests seguidas no ASan não acusa leak

**Post sugerido:** "Desenhando erros de API consistentes e validando JSON em C"

---

## Semana 4: SQLite

**Objetivo:** persistência real, com schema versionado.

**Tarefas**
- [ ] `db.c`: abrir conexão, aplicar `PRAGMA` (`foreign_keys`, `journal_mode=WAL`, `busy_timeout`)
- [ ] Sistema simples de migrações (`schema_version` + lista de scripts SQL)
- [ ] Criar as tabelas `api_keys`, `monitors`, `checks`, `incidents`, `webhooks`
- [ ] Repositório de monitores com **prepared statements** e `bind` (nunca concatenar SQL)
- [ ] Trocar o armazenamento em memória pelo banco
- [ ] Comando de CLI `./uptimed keys create --name "..."` que imprime a chave **uma única vez**
- [ ] Timestamps em epoch UTC (INTEGER) no banco e ISO 8601 na API
- [ ] Teste: matar o servidor, subir de novo e ver os dados lá

**Conceitos**
- Ciclo `prepare → bind → step → column → finalize`
- Índices de verdade (`checks(monitor_id, checked_at)`)
- Modelo de threads do SQLite (uma conexão por thread vs. uma conexão com mutex)

**Pronto quando**
- Dados persistem entre reinícios
- Tentativa de SQL injection (`name = "'; DROP TABLE monitors;--"`) é tratada como texto comum
- `sqlite3 uptimed.db ".schema"` mostra o schema esperado

**Armadilhas comuns**
- `bind` começa no índice **1**, `column` começa no **0**
- Esquecer `sqlite3_finalize` ou `sqlite3_reset` (vazamento e locks)
- `foreign_keys` é **por conexão**, e vem desligado por padrão

**Post sugerido:** "SQLite em C: prepared statements, WAL e por que eu nunca concateno SQL"

---

## Semana 5: Checker (cliente HTTP) + scheduler

**Objetivo:** o coração do produto: monitores sendo checados sozinhos, com detecção de queda e recuperação.

**Tarefas**
- [ ] Parser de URL (`http://host[:porta]/caminho`)
- [ ] Resolver DNS com `getaddrinfo`
- [ ] `connect` com timeout (socket não bloqueante + `poll`)
- [ ] Enviar `GET` (com `Host`, `User-Agent` e `Connection: close`) e ler a *status line*
- [ ] Medir latência com `clock_gettime(CLOCK_MONOTONIC)`
- [ ] Classificar erros (`dns_error`, `connection_refused`, `timeout`, `unexpected_status`, `invalid_response`)
- [ ] Gravar cada resultado na tabela `checks`
- [ ] Scheduler: uma thread que, a cada segundo, busca monitores vencidos e enfileira
- [ ] Pool de threads de check (fila com mutex + variável de condição)
- [ ] Máquina de estados: `unknown/up/down` com `failure_threshold`
- [ ] Abrir e fechar **incidents** nas transições
- [ ] Bloqueio de alvos privados (SSRF), com flag de desenvolvimento para liberar `127.0.0.1`

**Como testar**
```bash
# terminal 1: um "site" alvo
python3 -m http.server 9000
# terminal 2: subir o uptimed com alvos locais liberados
UPTIMED_ALLOW_PRIVATE_TARGETS=1 ./build/uptimed
# terminal 3: criar o monitor
curl -X POST localhost:8080/monitors -H "Authorization: Bearer $KEY" \
  -d '{"name":"local","url":"http://127.0.0.1:9000/","interval_seconds":30}'
# depois derrube o python (Ctrl+C) e observe o monitor virar "down"
```

**Pronto quando**
- Checks aparecem em `GET /monitors/:id/checks` sem você fazer nada
- Derrubar o alvo → após N falhas, estado `down` e um incident aberto
- Subir o alvo → estado `up` e incident fechado

**Armadilhas comuns**
- `getaddrinfo` bloqueia sem timeout próprio (por isso roda em thread de worker)
- Marcar `next_check_at` **antes** de enfileirar, senão o mesmo monitor é enfileirado duas vezes
- Ler a resposta inteira do alvo (só a *status line* importa; limite o que lê)

**Post sugerido:** "Escrevendo um cliente HTTP em C: DNS, timeout de conexão e medição de latência"

---

## Semana 6: Concorrência no servidor + autenticação + rate limiting

**Objetivo:** a API aguentar carga e proteger seus recursos.

**Tarefas**
- [ ] Thread pool de conexões HTTP (fila de `client_fd` + mutex + condvars)
- [ ] Timeouts de socket (`SO_RCVTIMEO`/`SO_SNDTIMEO`) contra conexões lentas
- [ ] Limite de conexões simultâneas
- [ ] Middleware de autenticação (`Authorization: Bearer <chave>`)
- [ ] Hash da chave (SHA-256) e comparação em tempo constante
- [ ] Isolamento: cada chave só enxerga os próprios monitores (404 para recurso alheio)
- [ ] Rate limiting por chave (token bucket) com `429` e `Retry-After`
- [ ] Rodar com `BUILD_TYPE=tsan` e corrigir data races
- [ ] Teste de carga com `wrk`/`ab` e registrar os números

**Pronto quando**
- `wrk -t2 -c50 -d15s http://127.0.0.1:8080/health` roda sem crash e sem erros
- TSan limpo nos fluxos principais
- Sem chave → 401; chave de outro dono → 404; excesso de requests → 429 com `Retry-After`

**Armadilhas comuns**
- Funções não thread-safe: `strtok`, `localtime`, `inet_ntoa`, `strerror` (use as versões `_r`)
- Segurar o mutex durante I/O (a fila trava e a performance cai)
- Deadlock por ordem inconsistente de locks

**Post sugerido:** "Thread pool em C: do `accept()` bloqueante ao teste de carga (com números)"

---

## Semana 7: Webhooks, uptime, status page e métricas

**Objetivo:** transformar o motor em produto: alertas, estatísticas e visibilidade.

**Tarefas**
- [ ] `GET /monitors/:id/uptime` (24h, 7d, 30d) com SQL agregado
- [ ] `GET /monitors/:id/incidents`
- [ ] CRUD de `/webhooks` (o `secret` é mostrado só na criação)
- [ ] Disparo de webhook nas transições `monitor.down` e `monitor.recovered`
- [ ] Assinatura `X-Uptimed-Signature` (HMAC-SHA256 do corpo)
- [ ] Retries com backoff (ex.: 5 s, 30 s, 5 min) e timeout de 5 s
- [ ] `GET /status` público (apenas monitores marcados como `public`)
- [ ] `GET /metrics` no formato de texto do Prometheus (contadores com `<stdatomic.h>`)
- [ ] **Stretch:** HTTPS no checker e nos webhooks com OpenSSL (a maioria dos destinos reais é HTTPS)
- [ ] **Stretch:** página HTML simples em `GET /` que consome `/status`

**Como testar o webhook sem serviço externo**
```bash
sudo dnf install nmap-ncat
ncat -l 9001          # mostra o POST cru chegando
# cadastre um webhook apontando para http://127.0.0.1:9001/ e derrube um monitor
```

**Pronto quando**
- Derrubar/subir um monitor gera as duas notificações, com assinatura verificável
- `/metrics` mostra contadores que mudam conforme você usa a API
- `/status` mostra o estado dos monitores públicos

**Post sugerido:** "Alertas por webhook com assinatura HMAC, feitos do zero em C"

---

## Semana 8: Qualidade, documentação e publicação

**Objetivo:** deixar o projeto com cara de profissional e publicar.

**Qualidade**
- [ ] Rodar tudo com ASan + UBSan, Valgrind e TSan; zerar os problemas
- [ ] Fuzz simples do parser (script que gera entradas aleatórias/malformadas)
- [ ] Testes de integração em shell (`scripts/integration.sh` com `curl`)
- [ ] `make test` roda unitários + integração
- [ ] Rotina de limpeza de `checks` antigos (retenção configurável)
- [ ] Revisar o checklist de segurança da documentação (seção 25)

**Entrega**
- [ ] `Containerfile` e execução com Podman
- [ ] GitHub Actions: build + testes a cada push
- [ ] Benchmarks no README (máquina, comando, resultados)
- [ ] README completo: o que é, diagrama de arquitetura, como rodar, exemplos de `curl`, decisões de design, limitações, próximos passos
- [ ] Prints/GIF do terminal (e da status page, se fez)
- [ ] Tag e release `v0.1.0` no GitHub

**Post final:** lançamento do projeto (veja o plano de conteúdo abaixo)

---

## Plano de conteúdo para o LinkedIn

Um post por semana mantém a constância e gera material para o post final. Formato que costuma funcionar:

1. **Gancho:** uma frase com o problema ou a surpresa ("Um `recv()` não é uma request HTTP").
2. **O que eu tentei / o que deu errado:** um trecho curto de código ou do terminal.
3. **O que aprendi:** 2 ou 3 pontos objetivos.
4. **Link do repo** e convite para feedback.

| Quando | Tema |
|---|---|
| Sem. 1 | Servidor HTTP com sockets na mão |
| Sem. 2 | Parser HTTP e o que acontece com requests malformadas |
| Sem. 4 | SQLite em C e prepared statements |
| Sem. 5 | Cliente HTTP, DNS e timeouts |
| Sem. 6 | Thread pool e resultados do teste de carga |
| Sem. 7 | Webhooks assinados com HMAC |
| Sem. 8 | **Lançamento:** o que construí, números, o que faria diferente |

Dicas: mostre números reais (latência, req/s), mostre bugs interessantes que você achou com os sanitizers, e seja honesto sobre limitações. Isso transmite mais credibilidade do que um projeto "perfeito".

---

## Se atrasar

**Ordem de corte** (corte de cima para baixo e nunca mexa no núcleo):

1. Página HTML da status page
2. HTTPS no checker/webhooks (webhooks só para `http://`)
3. Persistência de entregas de webhook e retries elaborados
4. Histograma de latência nas métricas
5. Fuzz do parser e container
6. `/metrics` completo (deixe só alguns contadores)

**Núcleo que não se corta:** sockets, parser, roteador, JSON, SQLite, checker + scheduler, auth, testes básicos, README.

**Versão de 6 semanas:** una as semanas 1 e 2, e as semanas 3 e 4 (CRUD já direto no SQLite, pulando a versão em memória).

**Sobrou tempo?** Keep-alive (`Connection: keep-alive`), `epoll` no lugar de thread por conexão, paginação por cursor, checagem de conteúdo (corpo contém texto X), checagem de certificado TLS e dias para expirar.

---

## Como me usar durante o projeto

- Mande **o trecho de código + o erro/saída + o que já tentou**. Para crashes, inclua a saída completa do ASan.
- Diga se quer **só uma dica**, uma **explicação do conceito** ou a **solução completa**.
- Peça **revisão de código** ao fim de cada semana: leaks, thread safety, tratamento de erro e segurança.
- Peça ajuda para **rascunhar os posts** e o README quando chegar a hora.
