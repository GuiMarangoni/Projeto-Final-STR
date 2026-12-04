# PROJECT_STATUS — str-miros-stm32

_Última atualização: 25/11/2026 (Fase 5 commitada; teste de herança transitiva adicionado, ainda não commitado)_

## Estado atual
- **Fase 1** commitada (`1e9dfdd`): o TCB virou classe, há `yield()`, um semáforo com fila FIFO e um PendSV `extern "C"`/`naked` com suporte a FPU (threads na PSP), com o kernel dividido em núcleo, *port* e BSP.
- **Fase 5** implementada: `rtos::Mutex` com Protocolo de Herança de Prioridade, que no EDF é herança de deadline, transitivo e com fila ordenada por urgência.
  - Na demo das 3 tarefas, sem protocolo (semáforo binário), H fica bloqueada por **200 ms** e perde o deadline em todo período (inversão ilimitada).
  - Com PIP, o bloqueio cai para **50 ms** (o resto da seção crítica de L) e nenhum deadline é perdido.
  - O trace mostra a herança e a restauração pareadas.
- **Fase 4** commitada (`b72c997`): base de tempo por software (fila de temporizadores sobre o tick global), escalonador **EDF** (ou RM, por opção) com precedência sobre as threads comuns, `rtos::PeriodicTask` (*run-to-completion*, ativação absoluta, estatísticas de deadline), `rtos::SoftTimer` e tempo de CPU por thread.
  - Com U = 96,25%, o EDF não perde nenhum deadline e mede a utilização exata de cada tarefa.
  - O RM perde deadlines em τ2 com resposta máxima de 85,1 ms, exatamente o valor da análise teórica.
- **Fase 3** commitada (`f90ff1f`): `rtos::BoundedFifo<T, N>` (buffer circular com 3 semáforos) e a demo com 2 produtores e 2 consumidores, que alterna entre buffer cheio e buffer vazio. Passa no teste automatizado nos modos preemptivo e cooperativo, sem perda, desordem ou corrupção de itens, e com o bloqueio passivo observado nos dois casos.
- **Fase 2** commitada (`5d61cf8`): o kernel está instrumentado com SEGGER SystemView, e o trace é transmitido ao vivo pela LPUART1. No Renode a UART fica exposta em TCP (porta 19111), e o teste automatizado com um host próprio que fala o protocolo do SystemView passa: nenhuma perda, todas as tarefas, ISR do SysTick, trocas de contexto e eventos de API.
- **Pendências:** nenhuma de conteúdo; os slides estão prontos e a seção 11 do README (uso de IA) está fechada. A visualização no aplicativo SEGGER SystemView já foi conferida e capturada. **Não haverá teste na placa física**: o professor definiu que o projeto roda somente no Renode (26/11/2026).

## Requisitos do enunciado × estado atual
Projeto: kernel determinístico em **C++20** para o STM32G474RE, evoluindo o MiROS em fases. Aplicação-alvo: controle de levitação pneumática. Fases 1 a 4 obrigatórias.

| Fase (peso) | Exigência | Estado |
|---|---|---|
| 1 (5%) | `yield()` cooperativo | **Feito** (`rtos::OS_yield`), verificado |
| 1 | `PendSV_Handler` com `extern "C"` + `naked` + `asm volatile` | **Feito** (`miros_port_cm4f.cpp`) |
| 1 | Thread e TCB como classes fortemente tipadas | **Feito** (`rtos::Thread`, `enum class ThreadState`, `std::span` para pilhas) |
| 1 | Semáforo com contador + fila de bloqueio (sem espera ativa) | **Feito** (`rtos::Semaphore`, fila FIFO intrusiva), verificado |
| 1 | Rodar na placa sem HardFault/UsageFault | **Feito**, verificado no Renode (a placa física não será usada, por definição do professor) |
| 2 (20%) | Trace SystemView/Trace Compass via memória, ITM ou UART; eventos de troca de contexto, ISRs, semáforos e API; linha do tempo contínua | **Feito** (SystemView via LPUART1), verificado no Renode com host próprio e no aplicativo SystemView 4.10b (pela ponte `tools/sysview_bridge.py`) |
| 3 (15%) | Produtor/consumidor em FIFO circular com semáforos (mutex + cheio + vazio), bloqueio passivo | **Feito** (`BoundedFifo`, `app_phase3.cpp`), verificado no Renode, inclusive pelo trace com os semáforos nomeados |
| 4 (20%) | Escalonador EDF + tarefa periódica *run-to-completion*, sem alocação dinâmica, base de tempo por software, portátil | **Feito**: EDF (+ RM para comparação), `PeriodicTask`, fila de temporizadores, `SoftTimer`. O núcleo não usa nenhum registrador do STM32 (só `OS_tickIsr` + relógio do *port*); o ELF não tem funções de *heap*. Verificado no Renode |
| 5 (20%) | PIP (herança de deadline no EDF); trace sem e com protocolo (3 tarefas) | **Feito**: `rtos::Mutex` (PIP) e `app_phase5.cpp`, nas duas condições, verificado no Renode pelas métricas e pelo trace. A herança **transitiva** e os mutexes **aninhados** foram verificados por `app_phase6` / `run-pip-chain.ps1` |
| Entrega | Git sem binários, README técnico, slides, declaração de uso de IA generativa | Git: **feito** (local, `main`). README: **feito**, com as capturas do SystemView (EDF × RM, Fase 5 sem e com PIP, cadeia) na Seção 9, com o autor (Guilherme Marangoni Radigonda); falta a complementação da seção de IA. Slides: **faltam** |

## Decisões de projeto (25/11/2026)
- **Fase 4:** escalonador **EDF** (deadline absoluto; prioridade dinâmica).
- **Fase 5:** **PIP** adaptado ao EDF, ou seja, *herança de deadline*: quem detém o recurso herda o deadline mais próximo entre as tarefas bloqueadas nele.
- **Fase 2:** **SEGGER SystemView** ao vivo **via UART** (LPUART1, a porta virtual do ST-LINK na placa, a 921 600 baud). No Renode, a UART é exposta em TCP 19111 (`CreateServerSocketTerminal`). O SystemView se conecta pelo gravador **IP**, sem precisar de porta COM virtual.
  - **Correção em 25/11/2026:** o SystemView 4.10b recusava a conexão (*Failed to receive target HELLO Message*). Um proxy de diagnóstico mostrou que, no modo IP, ele envia um hello de 32 bytes (`"SEGGER SystemView V4.10.02"`), que o `SEGGER_SYSVIEW_REC.c` não reconhece. Esse arquivo também só aceitava uma conexão por boot. O handshake agora é próprio (`sysview_uart.cpp`): aceita os dois formatos e reconexões.
  - O SystemView também exige a resposta de 32 bytes num único `recv()`, e o Renode a entrega fatiada. Por isso o aplicativo se conecta pela ponte `tools/sysview_bridge.py`, na porta 19112.
  - Verificado com o cliente próprio, nos dois formatos e com reconexão. **Confirmado pelo usuário no aplicativo SystemView 4.10b** (Renode + ponte, porta 19112), com os eventos da API nomeados.
- Timestamp do trace calculado pelo SysTick (ciclos de CPU a 170 MHz), e não pelo DWT, para valer igual na placa e no Renode (onde o DWT do `.repl` roda a 72 MHz).
- **Placa:** **não será usada.** O professor definiu que o projeto é executado e avaliado somente no Renode (confirmado em 26/11/2026). Todo o desenvolvimento e a validação são feitos no emulador.
- **Fase 1:** threads na **PSP** e ISRs na **MSP** (o MiROS original usava só a MSP). Contexto de FPU salvo por thread via EXC_RETURN + *lazy stacking*. Preempção por tick opcional (`MIROS_PREEMPTIVE`, ligada por padrão).

## Funcionalidades
| Funcionalidade | Arquivos | Estado |
|---|---|---|
| TCB `rtos::Thread` + frame inicial + marca d'água de pilha | miros.h/.cpp, miros_port_cm4f.cpp | Implementada, verificada (Renode) |
| Troca de contexto PendSV (PSP, r4–r11, EXC_RETURN, s16–s31 condicional) | miros_port_cm4f.cpp | Implementada, verificada; teste negativo confirma a sensibilidade |
| Escalonador round-robin + idle | miros.cpp `Kernel::sched` | Implementado, verificado |
| `OS_yield()` | miros.cpp | Implementado, verificado |
| `OS_delay()` / tick por software (`OS_tickIsr`, `OS_getTicks`) | miros.cpp, stm32g4xx_it.cpp | Implementado, verificado |
| `rtos::Semaphore` (wait/tryWait/signal, fila FIFO, uso em ISR no signal) | miros.h/.cpp | Implementado, verificado (wait/signal); `tryWait` e signal em ISR **não exercitados** |
| Preempção opcional (`MIROS_PREEMPTIVE`) | miros.h, CMakeLists.txt | Implementada, verificada nos dois modos |
| Clock 170 MHz + SysTick 100 Hz | bsp.cpp | Verificado no Renode |
| Asserções (`Q_onAssert` grava módulo/linha; para em Debug) | bsp.cpp | Implementado (não exercitado) |
| Emulação Renode 1.17 + GDB :3333 + VS Code | str-renode.resc, .vscode/ | Funcionando |
| Trace SystemView: tarefas, ready/bloqueio, trocas de contexto, idle, ISR SysTick, API (yield/delay/wait/signal/tryWait) | Core/Inc/miros_trace.h, Core/Trace/*, ThirdParty/SEGGER | Implementado. Verificado no Renode com `tools/sysview_capture.py` e no aplicativo SystemView 4.10b |
| Transporte LPUART1 921 600 baud, handshake próprio (hello UART "SV" e IP de 32 bytes, reconexão), comandos estendidos | Core/Trace/sysview_uart.cpp | Verificado no Renode com o cliente próprio (dois formatos, reconexão, START, GET_MODULE); aplicativo SystemView 4.10b: funcionando pela ponte |
| `rtos::BoundedFifo<T, N>` (put/get bloqueantes, semáforos nomeados no trace) | Core/Inc/bounded_fifo.h | Implementado, verificado (Fase 3) |
| Demo produtor/consumidor (2P/2C + supervisor, regimes cheio/vazio) | Core/App/app_phase3.cpp | Implementada, verificada nos dois modos |
| Seleção de aplicação (`MIROS_APP` = 1, 3 ou 4) | Core/Inc/app.h, Core/App/, CMakeLists.txt | Implementada |
| Fila de temporizadores (tempo por software), `OS_sleepUntil`, `SoftTimer` | miros.h/.cpp | Implementada, verificada (delays das Fases 1 e 3; reporter a 1 s na Fase 4) |
| Escalonador EDF / RM (`MIROS_SCHED_EDF`) + round-robin para threads comuns | miros.cpp `Kernel::sched/wake` | Implementado, verificado (Fase 4) |
| `PeriodicTask` (ativação absoluta, deadline, estatísticas) | miros.h/.cpp | Implementada, verificada |
| Tempo de CPU por thread (`cpuCycles`, `OS_getCycles`) | miros.cpp, miros_port.h | Implementado, verificado (CPU medida = C/T) |
| Demo de tarefas periódicas (τ1..τ3, U = 96,25%) | Core/App/app_phase4.cpp | Implementada, verificada com EDF e RM |
| `rtos::Mutex` com PIP (urgência efetiva, fila por urgência, entrega direta, restauração) | miros.h/.cpp | Implementado, verificado no cenário de 3 tarefas e na cadeia transitiva com mutexes aninhados |
| Teste de PIP em cadeia (H → B → M → A → L + interferente) | Core/App/app_phase6.cpp, tests/run-pip-chain.ps1 | Implementado, verificado, com teste negativo |
| Demo de inversão de prioridade (H/M/L), sem e com PIP | Core/App/app_phase5.cpp | Implementada, verificada |

## Problemas conhecidos
- **A1 (parcial):** `HAL_Init()` não é chamado: `HAL_GetTick()` fica parado durante a configuração do clock, e os retornos de `HAL_RCC_*Config` são ignorados. Na placa, se o PLL falhar, o tick fica errado sem aviso. No Renode, `HAL_RCC_ClockConfig` retorna erro (latência da flash não emulada), sem efeito na demo.
- **Cooperativo:** o período de tarefas com `OS_delay` atrasa (~4% na demo), porque o delay é relativo e espera a thread atual ceder. Esperado; a Fase 4 trará ativação periódica absoluta.
- **Round-robin:** `signal()` só troca de thread imediatamente se a CPU estiver na idle (não há prioridades). Será revisto no EDF.
- **M1 (contornado):** a CubeIDE gera `Debug/str-miros-cpp-stm32g474.elf`; o `.resc` usa `Debug/str-miros-stm32.elf` como padrão.
- **Renode/ambiente:** o Renode não aceita espaços em caminhos literais (use caminhos relativos a partir da pasta do projeto). O GDB do MSYS2 não conecta em `localhost` (use `127.0.0.1`).
- **Trace — limites conhecidos:**
  - A ISR da LPUART1 não aparece no trace (de propósito, para evitar realimentação).
  - Só o SysTick é ISR instrumentada; outras ISRs de aplicação precisam chamar `trace::isrEnter/Exit`.
  - Em 921 600 baud o fluxo médio da demo usa ~20% da banda (17,8 KB/s), e rajadas são absorvidas pelo buffer de 8 KB. Na placa, a taxa real do ST-LINK VCP ainda **precisa ser confirmada**.
- **Trace × CubeIDE:** pela CubeIDE o projeto compila sem trace (faltam os includes da SEGGER no `.cproject`).
- **B3 (BAIXO):** `.gitattributes.txt` não tem efeito (o nome correto seria `.gitattributes`).
- **B4 (BAIXO):** `.launch` contém caminhos absolutos de outra máquina (`/home/gian/...`).
- Resolvidos na Fase 1: M2 (FPU), M3 (pilhas), M4 (`OS_delay(0)`), B1 (`NDEBUG`), B2 (`<cstdint>`), B5 (git).

## Testes realizados (25/11/2026)
- **Fase 1 — `tests/run-phase1.ps1`** (Renode 1.17, 5 s simulados, Debug -O0):

  | Verificação | Preemptivo | Cooperativo |
  |---|---|---|
  | Build sem warnings / sem asserção / sem falha | OK | OK |
  | Handshake ping/pong (semáforos) | 662/662, 0 erros | 413/413, 0 erros |
  | `yield()` | 662 | 413 |
  | ticker/waiter (50 esperados) | 49 sinais / 49 eventos, waiter sempre Blocked | 48 / 48 (atraso cooperativo) |
  | Contexto da FPU (fpuA/fpuB) | 0 erros em 823 verificações; 324 giros preemptados | 0 erros em 824 |
  | Menor folga de pilha | 91 palavras (69 com o trace ligado) | 91 palavras |

- **Fase 2 — `tests/run-phase2.ps1`** (Renode 1.17, captura de 15 s pelo host via TCP 19111): 11/11 OK.
  - 42 400 pacotes (273 KB), **0 OVERFLOW**.
  - Tempo do alvo de 15,3 s, igual ao somatório dos timestamps.
  - 1530 ISRs do SysTick (100,0/s) e 10 015 trocas de contexto, com ready e bloqueio balanceados (4151/4151).
  - Eventos de API: yield 4258, delay 150, wait 3924, signal 3924.
  - As 7 tarefas aparecem pelo nome, e os eventos de API (IDs 32..42) são nomeados pelo arquivo de descrição `tools/SYSVIEW_MiROS.txt`.
- **PIP em cadeia — `tests/run-pip-chain.ps1`** (10 s simulados, 10 períodos): 13/13.
  - L herdou o deadline de M em 10 de 10 períodos e, **transitivamente, o de H** em 10 de 10.
  - L restaurou a base ao soltar A em 10 de 10.
  - **M continuou herdando de H depois de soltar A** (ainda segurava B) em 10 de 10, e restaurou a base ao soltar B em 10 de 10.
  - X nunca começou com H bloqueada; H teve resposta máxima de 53,4 ms (≤ 100 ms) e nenhuma tarefa perdeu deadline.
  - **Teste negativo:** sem `propagateInheritance` no `Mutex::lock()`, a herança transitiva caiu para 0/10, X interferiu em 10/10 e H perdeu 10/10 deadlines (resposta de 153,4 ms). O código foi restaurado (sem diferença em relação ao commit `64077b3`) e retestado.
- **Fase 5 — `tests/run-phase5.ps1`** (10 s simulados): sem PIP 11/11 e com PIP 12/12.

  | | Bloqueio máx. de H | H: perdas / resp.máx | M começou com H bloqueada | L herdou na SC |
  |---|---|---|---|---|
  | Sem protocolo (semáforo binário) | **200,1 ms** | 10/10 / 207,1 ms | 10 | 0 |
  | Com PIP (`rtos::Mutex`) | **50,1 ms** | 0/10 / 57,1 ms | 0 | 10 |

  - **Trace da app 5:** com PIP, 14/14 (12 *inherits* e 12 *restores*, nenhum `DEADLINE_MISS`); sem PIP, 13/13 (12 `DEADLINE_MISS` e nenhuma herança).
  - **Defeito corrigido durante o teste:** o primeiro trace emitia `PIP_restore` falsos, porque a herança era deduzida comparando a urgência efetiva com a base no momento em que o `PeriodicTask` trocava o deadline. Agora existe a *flag* explícita `inheriting_`.
  - **Regressão completa:** Fases 1 (14/14 e 13/13), 3 (16/16 e 16/16) e 4 (19/19 e 8/8), mais o trace das apps 1, 3 e 4 (11/11, 12/12 e 13/13).
- **Fase 4 — `tests/run-phase4.ps1`** (10 s simulados): EDF 19/19 e RM 8/8.

  | Tarefa (T/C) | EDF: jobs / perdas / resp.máx / CPU | RM: perdas / resp.máx |
  |---|---|---|
  | τ1 (50/25 ms) | 184 / 0 / 35,2 ms / 500 ‰ | 0 / **25,0 ms** (= C) |
  | τ2 (80/35 ms) | 115 / 0 / 65,1 ms / 437 ‰ | **46** / **85,1 ms** (análise: 85 ms) |
  | τ3 (200/5 ms) | 46 / 0 / 185,3 ms / 25 ‰ | 23 / 235,2 ms |
  | fundo (thread comum) | 36 ‰ (sobra teórica 37,5 ‰) | — |

  - **Trace da app 4:** 13/13, 0 OVERFLOW, 0 `DEADLINE_MISS` e 36,6 jobs/s (teórico 37,5).
  - **Regressão com o kernel novo** (fila de temporizadores e novo escalonador): Fase 1 com 14/14 e 13/13, Fase 3 com 16/16 e 16/16, trace das apps 1 e 3 com 11/11 e 12/12.
- **Fase 3 — `tests/run-phase3.ps1`** (10 s simulados): 16/16 OK nos modos preemptivo e cooperativo.
  - 422 itens produzidos e 414 consumidos; a diferença de 8 é o conteúdo do buffer.
  - 0 erros de ordem e 0 de corrupção; 4 trocas de regime; ocupação máxima de 8.
  - Produtores bloqueados com o buffer cheio em 472 ticks; consumidores bloqueados com ele vazio em 400 ticks.
  - CPU na idle no fim (espera passiva).
  - **Teste negativo:** `put()` sem bloquear quando cheio → o teste acusou perda (140 664 itens a mais), desordem e ausência de bloqueio. Código restaurado e retestado.
- **Trace da Fase 3 — `run-phase2.ps1 -App 3`:** 12/12 OK, 0 OVERFLOW, as 5 tarefas e os 3 semáforos nomeados (`fifo.notFull/notEmpty/mutex`).
- **Regressão da Fase 1 com o trace compilado:** 14/14 (preemptivo) e 13/13 (cooperativo). Build com `MIROS_TRACE=OFF` sem warnings. Arquivos de `Core/Trace` compilam vazios no estilo CubeIDE.
- **Teste negativo:** a primeira versão da ISR de RX perdia o comando `GET_MODULE` (2 bytes) e o teste detectou. Corrigido com a retenção dos comandos estendidos.
- **Teste negativo (Fase 1):** sem o salvamento de s16–s31 no PendSV, o teste acusou 588 erros de FPU, o que comprova a sensibilidade. O código foi restaurado e retestado.
- **Antes da Fase 1:** a demo dos 3 contadores bateu exatamente com os períodos no Renode 1.17, e a depuração por GDB (breakpoint, variáveis) funcionou.
- **Não testado:** o F5 de dentro do VS Code. (A placa física está fora do escopo, por definição do professor; o aplicativo SEGGER SystemView já foi testado.)

## Dependências importantes
GNU Arm toolchain (MSYS2 ucrt64, GCC 16.1), CMake + Ninja, gdb-multiarch, Renode 1.17.0 portable, STM32G4 HAL/CMSIS (em `Drivers/`), SEGGER SystemView V4.12.0 + RTT V8.58.0 (em `ThirdParty/SEGGER/`), Python 3.12 (para o cliente de captura e o teste da Fase 2). Para visualizar o trace: aplicativo SEGGER SystemView, a ser instalado pelo usuário.

## Últimas alterações
- 25/11/2026: diagnóstico inicial; toolchain, CMake e VS Code; Renode 1.17; correção do clock.
- 25/11/2026: `git init` + commit inicial (`294c05f`).
- 25/11/2026: **Fase 1** commitada (`1e9dfdd`).
- 25/11/2026: **Fase 2** commitada (`5d61cf8`).
- 25/11/2026: **Fase 3** commitada (`f90ff1f`).
- 25/11/2026: **Fase 4** commitada (`b72c997`).
- 25/11/2026: **Fase 5** commitada (`64077b3`).
- 25/11/2026: teste de herança transitiva e de mutexes aninhados, commitado (`c91ee2c`).
- 25/11/2026: `README.md` técnico (arquitetura, diagramas de pilha e de troca de contexto, temporização, PIP, análise das linhas do tempo, testes, limitações, uso de IA, licenças).

## Próximas tarefas recomendadas
1. Commit do README (com autorização).
2. ~~Capturas do SystemView para o README~~: **feito** (`docs/img/`, 5 imagens, Seção 9). Reutilizá-las nos slides.
3. ~~Completar a seção de IA do README~~: **feito** (o autor e a declaração de uso de IA já estão no README).
4. Slides da apresentação; conseguir a placa NUCLEO-G474RE para a validação física e a demonstração.
