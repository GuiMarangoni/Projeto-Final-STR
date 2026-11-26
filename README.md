# MiROS-STR — kernel determinístico de tempo real para o STM32G474RE

Projeto da disciplina de **Sistemas de Tempo Real** (UFSC): evolução do micronúcleo didático
**MiROS** (Miro Samek) para um kernel de tempo real em **C++20**, rodando no
**STM32G474RE** (NUCLEO-G474RE, ARM Cortex-M4F a 170 MHz). O desenvolvimento e a validação foram
feitos no emulador **Renode 1.17**.

> **Equipe:** _(preencher com os nomes dos integrantes)_
> **Repositório base:** `codigos.ufsc.br/gian.rb/str-miros-stm32`

## Sumário
1. [Estado por fase](#1-estado-por-fase)
2. [Como compilar, executar e testar](#2-como-compilar-executar-e-testar)
3. [Arquitetura](#3-arquitetura)
4. [Threads, pilhas e troca de contexto (Fase 1)](#4-threads-pilhas-e-troca-de-contexto-fase-1)
5. [Sincronização: semáforo e produtor/consumidor (Fases 1 e 3)](#5-sincronização-semáforo-e-produtorconsumidor-fases-1-e-3)
6. [Modelo de temporização independente e escalonador EDF (Fase 4)](#6-modelo-de-temporização-independente-e-escalonador-edf-fase-4)
7. [Herança de prioridade nativa — PIP (Fase 5)](#7-herança-de-prioridade-nativa--pip-fase-5)
8. [Instrumentação e trace com SEGGER SystemView (Fase 2)](#8-instrumentação-e-trace-com-segger-systemview-fase-2)
9. [Análise das linhas do tempo](#9-análise-das-linhas-do-tempo)
10. [Resumo dos testes automatizados](#10-resumo-dos-testes-automatizados)
11. [Limitações conhecidas](#11-limitações-conhecidas)
12. [Uso de IA generativa](#12-uso-de-ia-generativa)
13. [Licenças](#13-licenças)

---

## 1. Estado por fase

| Fase | Peso | O que foi entregue | Validação |
|---|---|---|---|
| 1 — Preparação e concorrência cooperativa | 5% | `rtos::Thread` (TCB como classe), `OS_yield()`, `rtos::Semaphore` com fila de bloqueio; `PendSV_Handler` `extern "C"` + `naked`; troca de contexto na PSP com suporte a FPU | `tests/run-phase1.ps1`: 14/14 (preemptivo) e 13/13 (cooperativo) |
| 2 — Visualizador de eventos (trace) | 20% | SEGGER SystemView ao vivo pela LPUART1 (porta COM virtual do ST-LINK); kernel instrumentado (tarefas, ISRs, semáforos, mutexes, API) | `tests/run-phase2.ps1`: sem perda de eventos, nas apps 1, 3, 4 e 5 |
| 3 — Produtor/consumidor | 15% | `rtos::BoundedFifo<T,N>` (buffer circular + 3 semáforos); 2 produtores e 2 consumidores | `tests/run-phase3.ps1`: 16/16 nos dois modos |
| 4 — Tarefa periódica e escalonador | 20% | Base de tempo por software (fila de temporizadores), **EDF** (e RM para comparação), `rtos::PeriodicTask`, `rtos::SoftTimer` | `tests/run-phase4.ps1`: EDF 19/19 e RM 8/8 |
| 5 — Protocolo de compartilhamento de recursos | 20% | `rtos::Mutex` com **PIP** (herança de deadline no EDF, transitiva); demo sem e com protocolo | `tests/run-phase5.ps1` (11/11 e 12/12); `tests/run-pip-chain.ps1` (13/13) |

> ⚠ **Validação somente em emulação.** O firmware foi executado e medido no Renode 1.17
> (modelo NUCLEO-G474RE), **não na placa física**. As capturas de tela do aplicativo SEGGER
> SystemView ainda não foram feitas: o trace foi validado com um cliente próprio do protocolo
> (ver a Seção 8).

---

## 2. Como compilar, executar e testar

**Ferramentas:**
- GNU Arm (`arm-none-eabi-gcc` 16.1), CMake e Ninja, via MSYS2 ucrt64;
- Renode 1.17;
- Python 3 (para o cliente de trace);
- opcional: o aplicativo SEGGER SystemView.

Detalhes do ambiente em [`CLAUDE.md`](CLAUDE.md).

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake --preset debug                       # padrão: MIROS_APP=5 (demo da Fase 5)
cmake --build --preset debug               # gera build/debug/str-miros-stm32.elf
```

**Opções de compilação (CMake):**

| Opção | Valores | Efeito |
|---|---|---|
| `MIROS_APP` | 1, 3, 4, 5, 6 | Aplicação de demonstração (`Core/App/app_phase<N>.cpp`) |
| `MIROS_SCHED_EDF` | 1 / 0 | Escalonador de tempo real EDF / Rate Monotonic |
| `MIROS_PIP` | 1 / 0 | App 5: recurso protegido por `Mutex` (PIP) / semáforo binário |
| `MIROS_PREEMPTIVE` | 1 / 0 | *Time-slicing* entre threads comuns |
| `MIROS_TRACE` | ON / OFF | Instrumentação SystemView |

**Executar no Renode:** use a tarefa "Renode: iniciar emulação" do VS Code ou o comando abaixo,
sempre a partir da pasta do projeto, porque o Renode não aceita espaços em caminhos.
```powershell
& "$env:LOCALAPPDATA\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe" --console -e '$binpath=@build/debug/str-miros-stm32.elf; include @str-renode.resc'
```

**Testes automatizados (Renode):**
```powershell
powershell -ExecutionPolicy Bypass -File tests/run-phase1.ps1 -Preemptive 1
powershell -ExecutionPolicy Bypass -File tests/run-phase2.ps1 -App 5 -Pip 1
powershell -ExecutionPolicy Bypass -File tests/run-phase3.ps1
powershell -ExecutionPolicy Bypass -File tests/run-phase4.ps1
powershell -ExecutionPolicy Bypass -File tests/run-phase5.ps1
powershell -ExecutionPolicy Bypass -File tests/run-pip-chain.ps1
```

---

## 3. Arquitetura

O kernel tem três camadas, e **só as duas inferiores conhecem o hardware**:

```
 ┌──────────────────────────────────────────────────────────────────────┐
 │ Aplicações (Core/App/app_phase<N>.cpp)  — escolhidas por MIROS_APP     │
 ├──────────────────────────────────────────────────────────────────────┤
 │ NÚCLEO PORTÁTIL  (Core/Inc/miros.h, Core/Src/miros.cpp)  namespace rtos│
 │  Thread (TCB) · Semaphore · Mutex(PIP) · PeriodicTask · SoftTimer      │
 │  escalonador EDF/RM + round-robin · fila de temporizadores · OS_*      │
 │  BoundedFifo (Core/Inc/bounded_fifo.h)                                 │
 ├──────────────────────────────────┬───────────────────────────────────┤
 │ PORT Cortex-M4F                  │ TRACE (opcional, MIROS_TRACE)      │
 │ miros_port.h / miros_port_cm4f   │ miros_trace.h (hooks) →            │
 │ PendSV (asm), frame inicial,     │ Core/Trace: SystemView + LPUART1   │
 │ seção crítica, relógio sub-tick  │ ThirdParty/SEGGER (SystemView/RTT) │
 ├──────────────────────────────────┴───────────────────────────────────┤
 │ BSP NUCLEO-G474RE (bsp.cpp, stm32g4xx_it.cpp)                          │
 │ clock 170 MHz, SysTick 100 Hz → OS_tickIsr(), vetores, falhas          │
 └──────────────────────────────────────────────────────────────────────┘
```

**Princípios:**
- **Sem alocação dinâmica.** Threads, pilhas (`std::array` passadas como `std::span`), semáforos,
  mutexes e temporizadores são objetos estáticos. O ELF não contém `malloc` nem `operator new`.
- **Tipagem forte.** O TCB é uma classe (`rtos::Thread`) com estados em `enum class ThreadState`,
  e as abstrações não são copiáveis.
- **Portabilidade do escalonamento.** O núcleo não acessa nenhum registrador do STM32. O único
  ponto de entrada de tempo é `OS_tickIsr()`, chamado pela ISR do temporizador da plataforma.
- **Instrumentação desacoplada.** O núcleo chama *hooks* (`rtos::trace::*`), que viram funções
  inline vazias quando o trace está desligado.

**Estrutura de diretórios:**
```
Core/Inc, Core/Src     kernel (miros.*), port, BSP, vetores (stm32g4xx_it.cpp)
Core/App               aplicações de demonstração por fase
Core/Trace             integração SystemView (hooks, timestamp, transporte UART)
ThirdParty/SEGGER      fontes oficiais SystemView V4.12.0 e RTT V8.58.0
Drivers                CMSIS e HAL da ST (terceiros)
tests                  testes automatizados no Renode (PowerShell)
tools                  sysview_capture.py — cliente host do protocolo SystemView
str-renode.resc, *.repl  plataforma e script do Renode (LPUART1 → TCP 19111)
```

---

## 4. Threads, pilhas e troca de contexto (Fase 1)

### 4.1 TCB (`rtos::Thread`)

| Campo | Uso |
|---|---|
| `sp_` | stack pointer salvo. **Precisa estar no offset 0**: o PendSV o acessa por `[r1, #0]` (garantido por `static_assert`) |
| `stack_` | região de pilha (`std::span`), pré-preenchida com `0xDEADBEEF` para medir a folga |
| `nextWaiter_` | encadeamento intrusivo nas filas de espera (semáforo/mutex) |
| `heldMutexes_`, `blockedOn_` | estado do PIP (mutexes detidos e mutex esperado) |
| `sleepTimer_` | nó da fila de temporizadores (despertar de delay/ativação) |
| `cpuCycles_` | tempo de CPU consumido (ciclos) |
| `period_`, `deadline_` | urgência **base** (0 = thread comum) |
| `effPeriod_`, `effDeadline_`, `effRt_`, `inheriting_` | urgência **efetiva** (com herança) |
| `state_`, `id_`, `name_` | estado, índice na tabela do kernel e nome (trace) |

### 4.2 Máquina de estados

```mermaid
stateDiagram-v2
    [*] --> Dormant
    Dormant --> Ready: Thread::start()
    Ready --> Running: escalonador escolhe (PendSV)
    Running --> Ready: preempção / OS_yield()
    Running --> Delayed: OS_delay() / OS_sleepUntil() / fim do job periódico
    Running --> Blocked: Semaphore::wait() / Mutex::lock() sem recurso
    Delayed --> Ready: temporizador vence (OS_tickIsr)
    Blocked --> Ready: signal() / unlock() (entrega direta)
```

### 4.3 Modelo de pilhas

Desde a Fase 1, as **threads usam a PSP** (*Process Stack Pointer*) e as **ISRs usam a MSP**.
No MiROS original, tudo rodava na MSP. Com a separação, as ISRs não consomem a pilha das threads,
e o padrão do Cortex-M é seguido.

**Pilha de uma thread suspensa** (endereços crescendo para baixo na figura):

```
   endereço alto  ┌──────────────────────────────┐
                  │ [S0..S15, FPSCR, reservado]  │ ← só se a thread usou a FPU
                  │  xPSR                         │   (frame estendido,
                  │  PC   (retorno)               │    lazy stacking)
                  │  LR                           │
                  │  R12                          │   empilhado pelo HARDWARE
                  │  R3 R2 R1 R0                  │   na entrada da exceção
                  ├──────────────────────────────┤
                  │ [S16..S31]                    │ ← só se EXC_RETURN[4] = 0
                  │  EXC_RETURN (LR do PendSV)    │   empilhado pelo SOFTWARE
                  │  R11 .. R4                    │   (PendSV_Handler)
   sp_ (TCB) ───► └──────────────────────────────┘
   endereço baixo   ... área livre (0xDEADBEEF) ...
```

**Frame inicial** (`port::initStackFrame`):
- xPSR = `0x01000000` (bit Thumb);
- PC = função da thread;
- **R0 = argumento** (usado pelo `PeriodicTask` para receber `this`);
- LR = `threadReturnTrap`, que dispara uma asserção se a função da thread retornar;
- EXC_RETURN = `0xFFFFFFFD`: modo Thread, PSP, frame sem FPU.

### 4.4 Troca de contexto (`PendSV_Handler`)

O PendSV é declarado `extern "C"` + `__attribute__((naked))`, e por isso o compilador não gera
prólogo nem epílogo. Ele roda com a **prioridade mínima**, então a troca nunca interrompe uma ISR.
O kernel decide a próxima thread (`OS_next`) e apenas *pende* o PendSV.

```mermaid
sequenceDiagram
    participant T as Thread A (PSP)
    participant K as Kernel (sched)
    participant P as PendSV (MSP)
    participant B as Thread B (PSP)
    T->>K: OS_yield / wait / delay / tick
    K->>K: escolhe OS_next (EDF/RM/RR)
    K->>P: SCB->ICSR = PENDSVSET
    P->>P: cpsid i
    P->>P: r0 = PSP; se EXC_RETURN[4]==0: vstmdb s16-s31
    P->>P: stmdb r4-r11, EXC_RETURN; OS_curr->sp_ = r0
    P->>P: miros_onContextSwitch() (tempo de CPU + trace)
    P->>P: OS_curr = OS_next; ldmia r4-r11, EXC_RETURN
    P->>P: se EXC_RETURN[4]==0: vldmia s16-s31; PSP = r0
    P->>B: cpsie i; bx lr (hardware restaura R0-R3, R12, LR, PC, xPSR [+S0-S15])
```

**FPU:** a placa tem FPU (ABI *hard-float*). Cada thread guarda o próprio EXC_RETURN, cujo bit 4
indica se ela usou a FPU:
- **s0–s15 e FPSCR** são preservados pelo *lazy stacking* do hardware;
- **s16–s31** são preservados pelo PendSV, só nas threads que usaram a FPU.

O teste da Fase 1 carrega s0–s31 em duas threads e força preempções no meio: foram **0 erros**
em mais de 800 verificações. Com o salvamento de s16–s31 desligado no PendSV, o mesmo teste
acusa centenas de erros, o que prova a sensibilidade.

### 4.5 Cooperação e preempção

- `OS_yield()` cede a CPU voluntariamente: o escalonador passa a vez à próxima thread pronta.
- `MIROS_PREEMPTIVE=1` liga o *time-slicing* por tick entre threads comuns. Com 0, elas só trocam
  em `yield`, `delay` ou `wait`.
- A preempção por urgência de tempo real (EDF/RM) é sempre ativa.
- Chamadas bloqueantes verificam por asserção que não estão em ISR, nem na idle, nem com
  interrupções desabilitadas.

---

## 5. Sincronização: semáforo e produtor/consumidor (Fases 1 e 3)

### 5.1 `rtos::Semaphore`

É um semáforo contador com **fila FIFO intrusiva**, encadeada pelo próprio TCB, sem memória extra.
- **`wait()`:** havendo crédito, consome. Sem crédito, a thread sai do conjunto de prontas
  (estado `Blocked`) e entra na fila. Não há espera ativa.
- **`signal()`:** acorda a primeira thread da fila e **transfere o crédito diretamente** para ela.
  Isso evita que outra thread "roube" o crédito antes da acordada rodar. Sem esperadores, o
  crédito é devolvido ao contador. Pode ser chamado de ISR.

### 5.2 `rtos::BoundedFifo<T, N>` (Fase 3)

```
  produtor:  notFull.wait() ─► mutex.wait() ─► buf[head]=x; head++ ─► mutex.signal() ─► notEmpty.signal()
  consumidor: notEmpty.wait() ─► mutex.wait() ─► x=buf[tail]; tail++ ─► mutex.signal() ─► notFull.signal()
```

- **`notFull`** começa em N: o produtor fica bloqueado quando o buffer está **cheio**.
- **`notEmpty`** começa em 0: o consumidor fica bloqueado quando o buffer está **vazio**.
- **`mutex`** (binário) dá exclusão mútua sobre `buf`, `head` e `tail`.
- **A ordem é sempre "vaga/item primeiro, mutex depois".** Uma thread nunca bloqueia esperando
  vaga ou item enquanto segura o mutex, o que evita deadlock.

**Demo (`app_phase3.cpp`):** 2 produtores, 2 consumidores e um supervisor. A cada 2 s o
supervisor alterna o regime, levando o buffer a cheio (produtores `Blocked`) ou a vazio
(consumidores `Blocked`). Cada item carrega o id do produtor e um número de sequência, e os
consumidores verificam ordem FIFO, integridade e conservação dos itens.

**Resultado:** 0 erros de ordem e 0 de corrupção; o produzido menos o consumido é igual ao
conteúdo do buffer. O bloqueio passivo foi observado nos dois regimes, e com todas as threads
bloqueadas a CPU fica na idle. Tirando o bloqueio do produtor, o teste acusa perda e desordem.

---

## 6. Modelo de temporização independente e escalonador EDF (Fase 4)

### 6.1 Base de tempo por software

```
 Hardware (BSP)            Núcleo portátil
 ┌────────────┐   100 Hz   ┌──────────────────────────────────────────────┐
 │ SysTick ISR│──────────► │ OS_tickIsr():                                 │
 └────────────┘            │   tickCtr++                                   │
   (único ponto de          │   while (fila.head.expiry <= tickCtr)         │
    contato com o           │       pop(head) → fire():                     │
    hardware de tempo)      │          • Thread: acorda (OS_delay/ativação) │
                            │          • SoftTimer: callback (+ rearma)     │
                            │   preempção (EDF) / time-slicing (comuns)     │
                            └──────────────────────────────────────────────┘
```

- A **fila de temporizadores** (`TimerNode`) é uma lista ordenada por **instante absoluto** em
  ticks, com comparação tolerante ao *wrap* do contador de 32 bits:
  `(int32_t)(a - b) < 0`.
- O custo por tick é proporcional ao número de temporizadores que vencem nele. No MiROS original,
  cada tick varria todas as threads.
- `OS_delay`, `OS_sleepUntil`, as ativações periódicas e `rtos::SoftTimer` usam essa mesma fila.
- **Para portar** para outra plataforma, basta chamar `OS_tickIsr()` a partir de qualquer
  temporizador periódico e fornecer as 3 funções de relógio do *port* (`cyclesPerTick`,
  `subTickCycles`, `tickPending`). O SysTick é do núcleo Cortex-M, não um periférico do STM32.

### 6.2 Escalonador

| Classe de thread | Critério | Preempção |
|---|---|---|
| Tempo real (`PeriodicTask`, ou thread comum que herdou urgência) | **EDF**: menor deadline absoluto efetivo; **RM** (`MIROS_SCHED_EDF=0`): menor período | Imediata quando uma thread mais urgente fica pronta |
| Comum (sem deadline) | Round-robin, só quando nenhuma de tempo real está pronta | *Time-slicing* por tick (`MIROS_PREEMPTIVE`) |
| Idle | Quando não há nenhuma thread pronta | — |

Em caso de empate de urgência, a thread atual é mantida, para evitar uma troca inútil.

### 6.3 `rtos::PeriodicTask` (run-to-completion)

```cpp
rtos::PeriodicTask tau1;
tau1.start(&job, ctx, {/*T*/ 5, /*D*/ 0 /*=T*/, /*offset*/ 0}, stack, "tau1");
```
```
 loop:  deadline = release + D            (gravado ANTES de voltar a ficar pronta)
        dorme até release (fila de temporizadores)
        job(ctx)                          (executa até o fim)
        resposta = fim − release; perda se resposta > D
        release += T                      (ativação absoluta: sem deriva)
```

**Tempo de CPU por thread:** é contabilizado em ciclos no PendSV, com resolução menor que um tick
(ciclos = ticks × (LOAD+1) + (LOAD − VAL)). Isso permite medir tempos de resposta e simular cargas
exatas: cada job consome exatamente C de CPU **da própria thread**, independentemente de
preempções.

---

## 7. Herança de prioridade nativa — PIP (Fase 5)

### 7.1 Modelagem

Com EDF, a "prioridade" de uma tarefa é o seu **deadline absoluto**. Por isso o PIP vira
**herança de deadline**; com RM, é herança de período. Cada thread tem duas urgências:
- **base:** período e deadline próprios;
- **efetiva:** a usada pelo escalonador.

```
 efetiva(t) = mais urgente entre { base(t),
                                   efetiva(w) para w = 1º esperador de cada mutex que t detém }
```

### 7.2 Algoritmo (`rtos::Mutex`)

**`lock()` com o mutex livre:** a thread vira dona e o mutex entra na lista `heldMutexes_` dela.

**`lock()` com o mutex ocupado:**
1. A thread entra na fila do mutex, **ordenada por urgência efetiva** (FIFO entre iguais), e fica
   `Blocked`.
2. O dono recalcula a urgência efetiva (`refreshEffective`) e **herda** a do esperador, se ela for
   maior.
3. **Transitividade** (`propagateInheritance`): se o dono também está bloqueado em outro mutex
   (`blockedOn_`), ele é reposicionado naquela fila e a herança sobe para o dono seguinte. A
   profundidade da cadeia é limitada, o que detecta espera circular.

**`unlock()`:**
1. O mutex sai da lista do dono, e o dono **recalcula** a urgência efetiva. Se ainda segurar
   outros mutexes com esperadores, continua herdando deles (caso aninhado); senão, **volta à base**.
2. O mutex é **entregue diretamente** ao esperador mais urgente, que passa a herdar dos
   esperadores restantes daquele mutex.
3. O escalonador roda de novo, porque o antigo dono pode ter perdido urgência.

Cada mudança gera um evento de trace `PIP_inherit` ou `PIP_restore`, com o nome da tarefa.

### 7.3 Cenário de demonstração (`app_phase5.cpp`, período de 1 s, EDF)

| Tarefa | Deadline | Fase | Comportamento |
|---|---|---|---|
| L (baixa) | 1000 ms | 0 | Usa o recurso por 60 ms |
| H (alta) | 100 ms | 10 ms | 2 ms de CPU, depois o recurso por 5 ms |
| M (média) | 300 ms | 20 ms | 150 ms de CPU, sem o recurso |

`MIROS_PIP=0` usa um **semáforo binário simples** (`Semaphore{1,1}`), a condição "sem
protocolo" do enunciado. `MIROS_PIP=1` usa o `rtos::Mutex`.

---

## 8. Instrumentação e trace com SEGGER SystemView (Fase 2)

### 8.1 Pontos de instrumentação

| Evento no kernel | Evento SystemView |
|---|---|
| `Thread::start` | `OnTaskCreate`; lista de tarefas (nome, pilha, período) no início da gravação |
| Thread fica pronta | `OnTaskStartReady` |
| Thread bloqueia (`Delayed`/`Blocked`) | `OnTaskStopReady` (causa 1 = delay, 2 = semáforo/mutex) |
| Troca efetiva no PendSV | `OnTaskStartExec` / `OnIdle` |
| `SysTick_Handler` | `RecordEnterISR` / `RecordExitISR[ToScheduler]` |
| API: yield, delay, `Sem_wait`/`signal`/`tryWait`, `Mutex_lock`/`unlock` | Eventos do módulo **"MiROS"** (chamada + retorno) |
| `PeriodicTask` | `Job` (o retorno traz o tempo de resposta em µs) e `DEADLINE_MISS` |
| PIP | `PIP_inherit` / `PIP_restore` (com o nome da tarefa) |
| Objetos | Semáforos e mutexes nomeados (`NameResource`) |

### 8.2 Transporte e temporização

- **UART:** LPUART1 (PA2/PA3, que é a porta COM virtual do ST-LINK/V3E), 921 600 baud, um byte
  por interrupção. A ISR da LPUART **não** é registrada no trace, para evitar realimentação.
- **Handshake próprio** (em `sysview_uart.cpp`, no lugar do `SEGGER_SYSVIEW_REC.c` da SEGGER):
  - aceita o *hello* curto `"SV"` + versão (gravador UART) e o de 32 bytes
    `"SEGGER SystemView Vx.yy.zz"` (gravador IP do SystemView 4.x); o `SEGGER_SYSVIEW_REC.c` só
    entendia o primeiro, e o SystemView 4.10 recusava a conexão (*Failed to receive target HELLO
    Message*);
  - aceita um novo *hello* a qualquer momento: o trace anterior é parado e descartado, e o
    `START` do novo host gera de novo a inicialização. Assim o SystemView reconecta sem reiniciar
    o alvo;
  - depois do `STOP`, o alvo não transmite mais nada até o próximo *hello*.
- **Comandos do host:** os de 2 bytes (por exemplo, `GET_MODULE`) são retidos até chegar o
  parâmetro. Sem isso, o SystemView processaria o comando pela metade.
- **Timestamp:** em ciclos de CPU (170 MHz), calculado pelo SysTick, e não pelo DWT. Assim ele é
  igual na placa e no Renode.
- ***Lock* do RTT por PRIMASK:** o padrão da SEGGER, por BASEPRI, não mascara o SysTick, que tem
  prioridade 0.
- **Renode:** a LPUART1 é exposta na porta TCP **19111**, e o SystemView se conecta pelo gravador
  **IP** por meio da ponte [`tools/sysview_bridge.py`](tools/sysview_bridge.py), na porta **19112**.
  O SystemView lê o *hello* de 32 bytes com uma única leitura do socket, mas a UART emulada o
  entrega fatiado em vários pacotes TCP. A ponte junta a resposta, repassa os dados do alvo sem
  alteração, tira dos comandos do SystemView o byte de tamanho que o gravador IP põe antes de
  cada um (o alvo usa o protocolo da UART, sem esse prefixo) e, ao desconectar, envia `STOP` e fecha a conexão de forma ordenada (um *reset* faz o Renode
  parar de aceitar conexões).
  - Rode `python tools/sysview_bridge.py` (ou a tarefa do VS Code "SystemView: ponte para o
    Renode") com o Renode já em execução.
  - No SystemView: *Target → Recorder Configuration → IP*, endereço `127.0.0.1`, porta `19112`.
- **Nomes dos eventos de API:** os eventos usam os IDs 32 + `trace::Api` (32..42), a mesma faixa
  das integrações de RTOS da SEGGER, como a do FreeRTOS. Os nomes (`OS_delay`, `Job`,
  `Mutex_lock`, `PIP_inherit`...) vêm de [`tools/SYSVIEW_MiROS.txt`](tools/SYSVIEW_MiROS.txt), que o
  SystemView carrega sozinho porque o alvo se identifica como `O=MiROS`. Para instalá-lo, uma vez:
  `powershell -ExecutionPolicy Bypass -File tools/install-sysview-description.ps1`, que pede UAC.
  Os módulos do SystemView (`SEGGER_SYSVIEW_RegisterModule`) foram testados e descartados: o
  SystemView 4.10b pedia as descrições sem parar e nunca as aplicava.
  - Na placa: *Recorder* **UART**, a porta COM do ST-LINK, a 921 600 baud.

**Validação sem o aplicativo:** [`tools/sysview_capture.py`](tools/sysview_capture.py) implementa
o lado host do protocolo (handshake nos dois formatos, START, pedido de módulos) e decodifica os
pacotes. Os testes fazem duas sessões seguidas (*hello* UART e depois *hello* IP, testando a
reconexão) e verificam:
- ausência de pacotes `OVERFLOW` (nenhuma perda);
- presença de todas as tarefas e da ISR do SysTick a 100 Hz;
- coerência do tempo do alvo.

Fluxo médio na demo da Fase 1: **17,8 KB/s**, cerca de 20% da banda a 921 600 baud.

---

## 9. Análise das linhas do tempo

> Os tempos abaixo foram **medidos no firmware** (contabilização de CPU em ciclos) e
> **confirmados pelo trace** capturado no Renode. Capturas do SystemView: EDF × RM (9.1),
> Fase 5 sem e com PIP (9.2) e herança transitiva (9.3).

### 9.1 EDF × RM (Fase 4, `app_phase4.cpp`)

Conjunto com U = 0,5 + 0,4375 + 0,025 = **0,9625**:

| Tarefa | T | C | EDF: perdas / resp. máx. / CPU medida | RM: perdas / resp. máx. |
|---|---|---|---|---|
| τ1 | 50 ms | 25 ms | 0 / 35,2 ms / 500 ‰ | 0 / **25,0 ms** (= C) |
| τ2 | 80 ms | 35 ms | 0 / 65,1 ms / 437 ‰ | **46** / **85,1 ms** |
| τ3 | 200 ms | 5 ms | 0 / 185,3 ms / 25 ‰ | 23 / 235,2 ms |
| thread de fundo (comum) | — | — | 36 ‰ (sobra teórica de 37,5 ‰) | — |

**Análise:**
- **EDF:** U ≤ 1 é condição necessária e suficiente para tarefas com D = T, então nenhuma perda era
  esperada. A utilização medida de cada tarefa coincide com C/T, e a thread de fundo recebe só a
  sobra.
- **RM:** o limite de Liu & Layland para 3 tarefas é 0,780 < 0,9625. A análise de tempo de
  resposta de τ2 dá R = 35 + ⌈R/50⌉·25: começando em R = 35, obtém-se 60 e depois **85 ms**, que é
  maior que T₂ = 80 ms. O valor medido (**85,1 ms**) confirma a análise.
- **τ1 sob RM:** responde em exatamente C = 25,0 ms, porque nunca sofre preempção.

**Captura no SystemView** (Renode, cerca de 11 s de execução, janela da Timeline de ~400 ms, que é
o hiperperíodo):

![Fase 4 com EDF no SystemView](docs/img/fase4-edf-systemview.png)

*EDF:* a Events List não tem nenhum `DEADLINE_MISS` em toda a gravação. τ1 e τ2 se alternam pelo
deadline absoluto mais próximo. Por isso há trechos em que τ2 roda os 35 ms inteiros sem ser
interrompida (*Max Run Time* de τ2 = 35,03 ms), o que o RM nunca permite. A carga de CPU
(Context) é τ1 50,10 %, τ2 43,63 % e τ3 2,57 %, que coincide com C/T (50 %, 43,75 % e 2,5 %). A
thread de fundo fica com a sobra, 3,34 %.

![Fase 4 com RM no SystemView](docs/img/fase4-rm-systemview.png)

*RM:* τ1 (menor período) preempta τ2 sempre que é liberada, e τ2 nunca roda mais que ~25 ms seguidos
(*Max Run Time* = 24,91 ms). A cada hiperperíodo de 400 ms aparecem dois `DEADLINE_MISS` de τ2,
com `late_us` entre 5 240 e 5 314. A resposta, portanto, é de ≈ 85,2–85,3 ms, contra D = 80 ms,
como previsto pela análise. Aparece também um `DEADLINE_MISS` de τ3, com `late_us` ≈ 35 750
(resposta ≈ 235,7 ms > 200 ms). A carga por tarefa é praticamente a mesma do EDF (49,92 %,
43,71 % e 2,46 %). A política não muda **quanto** cada tarefa executa, apenas **quando** executa,
e é isso que decide se os deadlines são cumpridos.

### 9.2 Inversão de prioridade sem e com PIP (Fase 5)

Linha do tempo de um período (ms), reconstruída das medições e da sequência de eventos do trace:

```
SEM protocolo (semáforo binário) — inversão ILIMITADA
 t(ms)  0    10 12   20                                       170        212 217
 L      ████ (A)··   ██                                         ██████████ │
 H           ░░▲bloqueia no recurso ─────────────────────────────────────▶██ H termina ~217 ms
 M                  ████████████████████████████████████████████ (150 ms)       > deadline 110 ms ✗
                    ▲ M (D=320) é mais urgente que L (D=1000) → preempta L
 Bloqueio de H ≈ 200 ms  (resto da SC de L + TODO o M)

COM PIP (rtos::Mutex)
 t(ms)  0    10 12             62  67                                     217
 L      ████ ··   ██████████████  │ (L herda D=110 de H: M não consegue preemptar)
 H           ░░▲bloqueia          ██ H termina ~67 ms  ≤ deadline 110 ms ✓
 M                                   ████████████████████████████████ (150 ms) ≤ 320 ms ✓
 Bloqueio de H ≈ 50 ms  (só o restante da seção crítica de L: limitado)
```

| Medição (10 períodos) | Sem protocolo | Com PIP |
|---|---|---|
| Bloqueio máximo de H | **200,1 ms** | **50,1 ms** |
| H: perdas de deadline / resposta máx. | 10/10 / 207,1 ms | 0/10 / 57,1 ms |
| M começou com H bloqueada | 10/10 | 0 |
| L herdou a urgência de H na seção crítica | 0 | 10/10 |
| Eventos de trace | 12 × `DEADLINE_MISS`, nenhuma herança | 12 × `PIP_inherit` + 12 × `PIP_restore`, nenhuma perda |

**Trace no SEGGER SystemView, sem PIP** (semáforo binário; Renode + `tools/sysview_bridge.py`):

![Fase 5 sem PIP no SystemView](docs/img/fase5-sem-pip-systemview.png)

O que a captura mostra (valores do CSV exportado, ~11 s gravados):
- **Timeline:** L_low (azul) pega o recurso. H_high chega, roda 2,06 ms e bloqueia em `Sem_wait`
  (`Task Block`, Reason=2). Logo depois M_mid (verde) é liberada e ocupa a CPU por **150 ms**
  seguidos. Só então L volta, termina a seção crítica e faz `Sem_signal`.
- **Events List:** o `Sem_wait` de H retorna depois de **200,26 ms**. Em **todos** os períodos sai um
  `DEADLINE_MISS` de H com `late_us = 107 383` (resposta ≈ 207,4 ms para D = 100 ms). São 11 perdas
  em 11 períodos, e não há nenhum `PIP_inherit`/`PIP_restore`.
- **Context:** M_mid tem *Max Run Time* de 149,97 ms e 14,20 % de CPU. H_high fica com só 0,71 %,
  porque passa quase todo o período esperando.

**Trace no SEGGER SystemView, com PIP** (Renode + `tools/sysview_bridge.py`):

![Fase 5 com PIP no SystemView](docs/img/fase5-com-pip-systemview.png)

O que a captura mostra:
- **Timeline:** L_low (azul) executa a seção crítica, H_high aparece por instantes e M_mid
  (verde) só roda depois que L libera o recurso. A anotação **47,3 ms** na linha de M é o tempo
  em que M ficou pronta sem rodar, porque L, com a urgência herdada de H, era mais urgente.
- **Events List:** o `Mutex_lock` de H retorna depois de **50,22 ms**, que é o bloqueio
  limitado pela seção crítica restante de L. O job de H termina em **57,30 ms**, abaixo do
  deadline de 100 ms. Logo depois, M inicia o job seguinte (`job=149`).
- **Context:** tempo máximo de execução de cada tarefa: H com 5,09 ms, L com 50,10 ms e M com
  149,97 ms, coerentes com os 2 + 5 ms de H, os 60 ms de seção crítica de L e os 150 ms de M.

**Análise:**
- **Sem protocolo**, o bloqueio de H é **ilimitado**: ele inclui a execução inteira de M, que não
  usa o recurso. Qualquer tarefa de urgência intermediária prolongaria a inversão.
- **Com PIP**, o bloqueio de H fica limitado à duração da seção crítica de L (≤ 60 ms; medido
  50 ms). Esse é o resultado teórico do PIP para um único recurso.

### 9.3 Herança transitiva e mutexes aninhados (`app_phase6.cpp`)

Na cadeia **H → (mutex B, com M) → (mutex A, com L)**, com um interferente X (D = 200 ms,
100 ms de CPU), em 10 de 10 períodos:
- L herda primeiro o deadline de M e depois, **transitivamente**, o de H;
- ao soltar A, L volta à base;
- ao soltar A, **M continua herdando de H**, porque ainda segura B com H esperando;
- ao soltar B, M volta à base;
- X nunca interfere, e H responde em 53,4 ms (≤ 100 ms).

Com a propagação transitiva desligada, L herda só o deadline de M, X preempta L e H perde todos os
deadlines (153,4 ms).

**Trace no SEGGER SystemView** (Renode + `tools/sysview_bridge.py`):

![Herança transitiva no SystemView](docs/img/cadeia-pip-systemview.png)

Sequência de um período, tirada do CSV exportado (tempos relativos à liberação de L):
- **0 ms:** L faz `Mutex_lock(mutexA)`.
- **10 ms:** M faz `Mutex_lock(mutexB)` e depois `Mutex_lock(mutexA)`, que bloqueia. Sai
  `PIP_inherit task=L_low`: é a herança direta, L recebe o deadline de M.
- **20 ms:** H roda 1,06 ms e faz `Mutex_lock(mutexB)`, que bloqueia. Saem `PIP_inherit task=M_mid`
  e, em seguida, `PIP_inherit task=L_low`: é a propagação **transitiva** pela cadeia
  H → M → L.
- **30 ms:** X_interf fica pronta, mas L continua rodando (`ISR Exit — Returns to L_low`). X só
  executa **43,9 ms** depois (`runs after 43.886 ms`), quando H já terminou.
- **≈ 62 ms:** L faz `Mutex_unlock(mutexA)` e `PIP_restore task=L_low`. M recebe A (bloqueada
  por 51,5 ms), solta A e B e faz `PIP_restore task=M_mid`. H recebe B (bloqueada por 47,7 ms).
- O job de H termina **53,8 ms** depois de começar, dentro do deadline. Não há nenhum
  `DEADLINE_MISS` na gravação (~12 s).

Cada período tem 3 `PIP_inherit` (L herda duas vezes, primeiro de M e depois de H) e
2 `PIP_restore` (um por dono que volta à base). O *Context* confirma a ordem da timeline:
X_interf tem *Max Run Time* de 99,99 ms e 10,35 % de CPU, e só roda depois que a cadeia termina.

---

## 10. Resumo dos testes automatizados

Todos os testes rodam no Renode a partir do código-fonte: compilam a variante, executam N segundos
simulados e leem as variáveis de resultado pelos endereços do ELF.

| Script | Verificações | Sensibilidade comprovada (teste negativo ou defeito detectado) |
|---|---|---|
| `run-phase1.ps1` | 14 / 13 | Sem salvar s16–s31 no PendSV → 588 erros de FPU |
| `run-phase2.ps1` | 11–14 por app | Detectou a perda do comando `GET_MODULE` (2 bytes) e os eventos `PIP_restore` falsos (ambos corrigidos) |
| `run-phase3.ps1` | 16 / 16 | `put()` sem bloquear quando cheio → perda e desordem |
| `run-phase4.ps1` | 19 (EDF) + 8 (RM) | O RM funciona como controle: perde deadlines em τ2 |
| `run-phase5.ps1` | 11 (sem PIP) + 12 (com PIP) | Sem PIP → inversão ilimitada detectada |
| `run-pip-chain.ps1` | 13 | Sem propagação transitiva → H perde 10/10 deadlines |

Todos os builds terminam com **0 warnings** (`-Wall`, GCC 16.1).

---

## 11. Limitações conhecidas

- **Placa física não testada.** Tudo foi validado no Renode. Na placa ainda falta conferir o clock
  de 170 MHz (o retorno de `HAL_RCC_*Config` é ignorado), a taxa real da porta COM virtual do
  ST-LINK e a sincronia do trace com a execução física.
- **Aplicativo SystemView não conferido.** O protocolo foi validado com o cliente próprio; faltam
  as capturas de tela do SystemView.
- **Resolução do tick: 10 ms.** Períodos e deadlines são múltiplos de 10 ms. A medição de tempo
  tem resolução de ciclos.
- **Inserção na fila de temporizadores: O(n).** Ela é feita fora do tick, exceto no rearme de
  `SoftTimer` periódico. O EDF escolhe a próxima thread em O(n) sobre a bitmask de prontas
  (n ≤ 32).
- **Pela STM32CubeIDE, o projeto compila sem trace:** o `.cproject` não tem os includes da SEGGER.
  O build principal é o CMake.
- **Mutex:** não é recursivo, e não há protocolo de teto (PCP); deadlocks por espera circular são
  apenas detectados por asserção.

---

## 12. Uso de IA generativa

Conforme exigido pelas diretrizes da disciplina:

- **Ferramenta e modelo:** Claude Code (Anthropic), executado no aplicativo desktop e na extensão
  do VS Code, com o modelo **Claude Sonnet 5.5**.
- **Como foi usado** (a partir do repositório base, fase a fase, com autorização da equipe para
  cada etapa e cada commit):
  - **Diagnóstico** do código inicial (o port do MiROS), dos problemas de configuração e do
    ambiente.
  - **Preparação do ambiente:** toolchain via MSYS2, build CMake e configuração do VS Code,
    instalação do Renode 1.17 e integração dos arquivos `.resc`/`.repl` fornecidos.
  - **Implementação**, a pedido da equipe, das extensões de cada fase descritas neste README:
    classes do kernel, PendSV com FPU, semáforos, FIFO, integração com o SystemView, fila de
    temporizadores, EDF/RM, `PeriodicTask`, `Mutex` com PIP e as aplicações de demonstração.
  - **Testes automatizados** no Renode, incluindo os testes negativos, e o cliente de captura do
    protocolo SystemView.
  - **Documentação:** `CLAUDE.md`, `PROJECT_STATUS.md`, `CHANGELOG.md` e este README.
- **Verificação:** todo resultado numérico citado aqui vem de execuções reais dos testes no Renode.
  Nada foi estimado sem execução. Os defeitos encontrados durante o desenvolvimento estão
  registrados no `CHANGELOG.md` e no `PROJECT_STATUS.md`.
- **Responsabilidade da equipe:** _(a equipe deve completar: revisão realizada, partes estudadas,
  decisões tomadas pelos integrantes)_. As diretrizes determinam que os autores sejam capazes de
  explicar qualquer ponto do código; pontos não dominados são considerados não feitos.

---

## 13. Licenças

| Componente | Licença |
|---|---|
| MiROS (base do kernel, © 2018 Miro Samek) e extensões deste projeto | GPL-3.0-or-later |
| SEGGER SystemView V4.12.0 e RTT V8.58.0 (`ThirdParty/SEGGER`) | Tipo BSD (ver `LICENSE.md` de cada pasta) |
| CMSIS (`Drivers/CMSIS`) | Apache-2.0 |
| STM32G4 HAL e arquivos de dispositivo da ST (`Drivers/`) | BSD-3-Clause (ver `LICENSE.txt`) |
