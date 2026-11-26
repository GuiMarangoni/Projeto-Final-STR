# CLAUDE.md — str-miros-stm32

## Objetivo
Projeto final da disciplina de Sistemas de Tempo Real (UFSC): port em C++ do **MiROS** (MInimal Real-time OS, Miro Samek, GPL-3.0) para o **STM32G474RE** (Nucleo-G474RE, Cortex-M4F), executado no emulador **Renode**. Por definição do professor, não há placa física: toda a validação e a avaliação são no Renode. Autor: Guilherme Marangoni Radigonda.

## Tecnologias
- C++20 (código do RTOS e da aplicação) + C11 (HAL/CMSIS/sistema) + assembly GNU (startup)
- Build: **CMake + Ninja** (`CMakeLists.txt`, `CMakePresets.json`, `gcc-arm-none-eabi.cmake`), usado no VS Code. O projeto STM32CubeIDE (`.project`, `.cproject`) continua válido em paralelo; ao mudar opções de compilação, mantenha os dois coerentes.
- Toolchain GNU Arm (`arm-none-eabi-gcc/g++`), FPU `fpv4-sp-d16`, ABI **hard-float**
- STM32G4 HAL (só os módulos GPIO, EXTI, DMA, RCC, FLASH, PWR, CORTEX habilitados em `stm32g4xx_hal_conf.h`)
- Renode **1.17.0** (`str-renode.resc` + `nucleog474re-1.17.repl`), servidor GDB na porta 3333. O `nucleog474re.repl` antigo serve para o Renode 1.16.

## Arquitetura (a partir da Fase 1)
O kernel é dividido em três camadas. Só o *port* e a BSP conhecem o hardware.
- **Núcleo portátil:** `Core/Inc/miros.h` + `Core/Src/miros.cpp`, no namespace `rtos`.
  - `class Thread` é o TCB. `sp_` **precisa** ser o primeiro membro (o PendSV usa o offset 0, garantido por `static_assert`). Estados em `enum class ThreadState`: Dormant, Ready, Running, Delayed, Blocked.
  - `class Semaphore` é um contador com fila FIFO intrusiva, encadeada pelo próprio TCB (`nextWaiter_`). `wait()` bloqueia sem espera ativa; `signal()` transfere o crédito direto à primeira thread da fila.
  - `class Kernel` (interna ao `.cpp`) guarda a tabela de threads, as bitmasks `readySet_` e `rtMask_`, a fila de temporizadores e o escalonador.
  - **Escalonador (Fase 4):** threads de tempo real (`period_ > 0`, criadas por `PeriodicTask`) têm precedência e são escolhidas por **EDF** (menor `deadline_` absoluto, com comparação tolerante ao *wrap* do contador) ou por **RM** (menor período), conforme `MIROS_SCHED_EDF` (1 = EDF, padrão; 0 = RM, para comparação).
    - Threads comuns (`period_ = 0`) rodam em **round-robin** quando nenhuma de tempo real está pronta.
    - `Kernel::wake()` preempta na hora se a thread acordada for de tempo real e mais urgente, ou se a CPU estiver na idle.
    - Empate de urgência mantém a thread atual.
  - **Base de tempo por software:** `OS_tickIsr()` é a **única** ligação com o hardware e só incrementa `tickCtr_` e dispara a **fila de temporizadores** (`TimerNode`, lista ordenada por instante absoluto). O custo por tick é proporcional ao número de temporizadores que vencem.
    - Usam essa fila: o `OS_delay`/`OS_sleepUntil` (com o `sleepTimer_` embutido no TCB), as ativações periódicas e o `rtos::SoftTimer`, cujo callback roda na ISR do tick e pode ser periódico, sem deriva.
  - **`rtos::PeriodicTask`** é *run-to-completion*.
    - Ativação absoluta (`release += T`, sem deriva), deadline relativo D ≤ T (0 = T) e *offset*.
    - O deadline absoluto é gravado **antes** de a thread voltar a ficar pronta.
    - Estatísticas: jobs, perdas, resposta máxima e atraso máximo, em µs.
    - A thread recebe `this` em R0 (`Thread::start(handler(void*), arg, ...)`).
  - **`rtos::Mutex` com PIP (Fase 5):** o escalonador usa a urgência **efetiva** da thread (`effRt_/effDeadline_/effPeriod_`); a base (`period_/deadline_`) fica separada.
    - `Kernel::refreshEffective(t)` = base ou o esperador mais urgente dos mutexes que `t` detém (`heldMutexes_`). Com EDF isso é herança de **deadline**; com RM, de período. Uma thread comum que herda passa a contar como tempo real (`rtMask_`).
    - A herança é transitiva (`propagateInheritance`, pela cadeia `blockedOn_` → dono; profundidade limitada por `MAX_THREADS`).
    - A fila de espera é ordenada por urgência efetiva; o `unlock()` entrega o mutex direto ao esperador mais urgente e restaura o dono.
    - `inheriting_` marca quando a urgência efetiva veio de um esperador. Os eventos de trace `PIP_inherit`/`PIP_restore` saem pareados.
    - O mutex não é recursivo, não pode ser usado em ISR, e só o dono pode liberá-lo.
  - **Tempo de CPU por thread:** `Thread::cpuCycles()`, contabilizado em `miros_onContextSwitch()` (no PendSV) com `OS_getCycles()` = ticks × `cyclesPerTick` + sub-tick (funções do *port*).
  - API pública: `OS_init(span)`, `OS_run`, `OS_yield`, `OS_delay`, `OS_sleepUntil`, `OS_getTicks`, `OS_getCycles`, `OS_cyclesPerTick`, `OS_threadCount/At` e `OS_tickIsr`.
  - `MIROS_PREEMPTIVE` (1 por padrão) liga o *time-slicing* por tick entre threads comuns. Com 0, elas só trocam em yield, delay ou wait. A preempção de tempo real (EDF/RM) é sempre ativa.
  - Tudo é estático, sem alocação dinâmica. As pilhas são `std::array`, passadas como `std::span<uint32_t>` (mínimo `MIN_STACK_WORDS` = 96) e pré-preenchidas com 0xDEADBEEF (`Thread::stackFreeWords()` mede a folga).
- ***Port* Cortex-M4F:** `Core/Inc/miros_port.h` + `Core/Src/miros_port_cm4f.cpp`.
  - `port::CriticalSection` (RAII sobre o PRIMASK, aninhável), `requestContextSwitch()` (pende o PendSV), `inIsr()`, `irqEnabled()`, `initStackFrame(top, entry, arg)` (o arg vai em R0) e o relógio sub-tick: `cyclesPerTick()`, `subTickCycles()` e `tickPending()`. Esse relógio usa o SysTick, que é do núcleo Cortex-M e não um timer do STM32.
  - `PendSV_Handler` é `extern "C"` + `naked`, em assembly básico. Usa `OS_curr`/`OS_next`, que têm **linkage C** (definidos em `miros.cpp`).
  - As threads rodam na **PSP** e as ISRs na **MSP**. Cada thread guarda o próprio EXC_RETURN. Se o bit 4 for 0, a thread usou a FPU, e o PendSV salva/restaura s16–s31; s0–s15 e FPSCR ficam por conta do *lazy stacking* do hardware.
- **BSP:** `Core/Src/bsp.cpp`.
  - `SystemClock_Config` liga o clock do PWR e configura HSI→PLL a 170 MHz.
  - `OS_onStartup` programa o SysTick a 100 Hz usando a constante `SYSCLK_HZ` = 170 MHz, e **não** `SystemCoreClockUpdate()`, porque no Renode o RCC é um stub e o valor lido sai errado.
  - `OS_onIdle` (WFI só com `NDEBUG`). `Q_onAssert` grava `Q_assertModule`/`Q_assertLine` e, em Debug, para num laço; com `NDEBUG`, reseta.
- `Core/Src/stm32g4xx_it.cpp`: handlers de falha, `SysTick_Handler` (→ `HAL_IncTick` + `rtos::OS_tickIsr`) e a **tabela de vetores em C++** (`vectors[]` em `.isr_vector`). A tabela do startup da ST está **comentada de propósito**. Os handlers têm linkage C (`extern "C"` em `stm32g4xx_it.h`).
- `Core/Src/main.cpp`: só `OS_init` → `app::start()` → `OS_run` (a pilha da idle fica aqui).
- **Aplicações** (`Core/App/app_phase<N>.cpp`, escolhida por `MIROS_APP` no CMake; o padrão é 5; ver `Core/Inc/app.h`).
  - `app_phase5.cpp`: a inversão de prioridade clássica, com período de 1 s para todas.
    - **L** tem D = 1000 ms e usa o recurso por 60 ms.
    - **H** tem D = 100 ms e fase de 10 ms: 2 ms de CPU e depois 5 ms com o recurso.
    - **M** tem D = 300 ms e fase de 20 ms: 150 ms de CPU, sem usar o recurso.
    - `MIROS_PIP=1` usa um `rtos::Mutex`; `MIROS_PIP=0` usa um semáforo binário (`Semaphore{1,1}`), a condição "sem protocolo" do enunciado.
    - Resultado esperado: sem PIP, H fica bloqueada cerca de 200 ms e perde o deadline em todo período; com PIP, o bloqueio cai para cerca de 50 ms e nenhum deadline é perdido.
  - `app_phase6.cpp`: teste da herança **transitiva** e de mutexes **aninhados**, numa cadeia H → B → M → A → L, com um interferente X. Verifica a cada período a herança direta e a transitiva, a restauração de L, que M continua herdando de H depois de soltar A (ainda segura B), a restauração de M e que X não interfere.
  - `app_phase4.cpp`: τ1 (50/25 ms), τ2 (80/35 ms) e τ3 (200/5 ms), com U = 96,25%. A carga é simulada consumindo exatamente C de CPU **da própria thread** (`burnUs` com `cpuCycles`). Há também uma thread comum `background` e uma `reporter`, acordada a cada 1 s por um `SoftTimer` via semáforo, que publica a utilização medida (`taskResult[]`). O EDF não perde deadlines; o RM perde em τ2 (R2 = 85 ms > 80 ms). Cada arquivo só gera código quando `MIROS_APP == N`, o que permite compilar pela CubeIDE.
  - `app_phase1.cpp`: ping/pong (handshake por semáforos), worker (yield), ticker/waiter (delay + semáforo) e fpuA/fpuB (contexto da FPU).
  - `app_phase3.cpp`: produtor/consumidor, com 2 produtores, 2 consumidores e um supervisor que alterna a cada 2 s entre buffer cheio (produtores bloqueados) e buffer vazio (consumidores bloqueados). Cada item = (produtor+1)<<28 | sequência. A demo verifica ordem FIFO por produtor, integridade e conservação.
  - As threads têm nome (`start(handler, stack, "nome")`), usado pelo trace.
- **`rtos::BoundedFifo<T, N>`** (`Core/Inc/bounded_fifo.h`): buffer circular com os semáforos `notFull_` (N), `notEmpty_` (0) e `mutex_` (binário). A ordem é sempre "vaga/item primeiro, mutex depois", para evitar deadlock. `nameForTrace()` dá nome aos três semáforos no SystemView, via `trace::nameResource`.
- **Trace (Fase 2): SEGGER SystemView via LPUART1** (`MIROS_TRACE`, ligado por padrão no CMake).
  - `Core/Inc/miros_trace.h` define os *hooks* que o núcleo chama: criação de thread, ready/not-ready, troca de contexto, entrada e saída de ISR, chamada e retorno de API. Com `MIROS_TRACE=0` todos são funções inline vazias.
  - `Core/Trace/miros_trace_sysview.cpp` liga esses *hooks* ao SystemView: lista de tarefas, eventos de API com ID **32 + `trace::Api`** (sem módulos), nomeados por `tools/SYSVIEW_MiROS.txt` (carregado pelo SystemView por `O=MiROS`; instale com `tools/install-sysview-description.ps1`) e timestamp em ciclos de CPU calculado pelo SysTick (`uwTick*(LOAD+1)+(LOAD-VAL)`). Por isso o `HAL_IncTick()` **precisa** ser a 1ª instrução do `SysTick_Handler`.
  - `Core/Trace/sysview_uart.cpp` é o transporte: LPUART1 em PA2/PA3 (AF12), 921 600 baud, um byte por interrupção.
    - O handshake é **próprio**; o `SEGGER_SYSVIEW_REC.c` não é mais compilado. Ele aceita o hello curto `"SV"`+2 bytes (gravador UART) e o de 32 bytes `"SEGGER SystemView V4.10.02"`+zeros (gravador **IP** do SystemView 4.x, que é o usado com o Renode), e responde no mesmo formato (`"SEGGER SystemView V3.32.00"`).
    - Um novo hello é aceito a qualquer momento: `SEGGER_SYSVIEW_Stop()` + descarte do buffer de subida, para o `START` do novo host receber a inicialização de novo. O byte `'S'` nunca é um comando válido, por isso marca o início de um hello mesmo durante a gravação.
    - Depois do `STOP`, o alvo para de transmitir até o próximo hello. Sem isso, o Renode retém os bytes e os entrega ao próximo cliente antes da resposta ao hello.
    - A ISR da LPUART **não** é registrada no trace, para não criar realimentação.
    - Comandos estendidos do host (≥ 128) são retidos até chegar o byte de parâmetro (correção necessária para o `GET_MODULE`).
  - A troca de contexto é registrada pelo PendSV, que chama `miros_onContextSwitch()` (C, com interrupções desabilitadas). Essa função não pode usar a FPU.
  - O RTT usa *lock* por PRIMASK, e não BASEPRI, porque o SysTick tem prioridade 0. O buffer do SystemView tem 8 KB.
  - Fontes da SEGGER (SystemView V4.12.0, RTT V8.58.0, licença tipo BSD) ficam em `ThirdParty/SEGGER/`, sem edição; a configuração do projeto fica em `Core/Trace/`.
  - A CubeIDE não tem os includes da SEGGER: pela IDE, o projeto compila **sem** trace (os arquivos de `Core/Trace` ficam vazios).

## Estrutura
```
Core/Inc, Core/Src, Core/Startup   código do projeto
Drivers/CMSIS, Drivers/STM32G4xx_HAL_Driver   código de terceiros (não editar)
STM32G474RETX_FLASH.ld / _RAM.ld   linker scripts (o FLASH é o usado)
str-renode.resc   script do Renode (variáveis $binpath e $repl; padrão: nucleog474re-1.17.repl)
nucleog474re-1.17.repl / nucleog474re.repl   descrição da placa para o Renode 1.17 / 1.16
                                          (originais em ../Arquivos para RENODE-20261113)
str-miros-stm32.launch   depuração remota GDB (STM32CubeIDE)
CMakeLists.txt, CMakePresets.json, gcc-arm-none-eabi.cmake   build CMake/Ninja
.vscode/   tarefas, depuração e configurações do VS Code
Core/App/   aplicações de demonstração por fase (MIROS_APP)
tests/RenodeTest.psm1   funções comuns dos testes (build, Renode, leitura de variáveis, relatório)
tests/run-phase1.ps1   teste automatizado da Fase 1 no Renode (MIROS_APP=1)
tests/run-phase2.ps1   teste automatizado da Fase 2 (trace) no Renode (-App 1 ou 3)
tests/run-phase3.ps1   teste automatizado da Fase 3 (produtor/consumidor) no Renode
tests/run-phase4.ps1   teste automatizado da Fase 4 (EDF e RM) no Renode
tests/run-phase5.ps1   teste automatizado da Fase 5 (sem e com PIP) no Renode
tests/run-pip-chain.ps1   teste da herança transitiva / mutexes aninhados (MIROS_APP=6)
tools/sysview_capture.py   cliente host do protocolo SystemView (captura + decodificação)
tools/sysview_bridge.py   ponte SystemView (porta 19112) <-> Renode (19111); necessária para o aplicativo SystemView
tools/SYSVIEW_MiROS.txt   nomes dos eventos de API (IDs 32..42) para o SystemView
tools/install-sysview-description.ps1   copia o SYSVIEW_MiROS.txt para a pasta Description do SystemView (UAC)
Core/Trace/   integração do trace (SystemView + LPUART1) e configs SEGGER
ThirdParty/SEGGER/   fontes oficiais SystemView/RTT (não editar)
build/   saída do build (ignorada pelo .gitignore)
```

## Dependências / ambiente
- Toolchain do **MSYS2 ucrt64** (instalada em 25/11/2026): `mingw-w64-ucrt-x86_64-arm-none-eabi-{gcc,newlib,binutils}` (GCC 16.1), `-cmake`, `-ninja`, `-gdb-multiarch`, todos em `C:\msys64\ucrt64\bin`. No MSYS2 atual, os pacotes ARM só existem para ucrt64, não para mingw64.
- Os caminhos `C:/msys64/ucrt64/bin` estão fixos em `CMakePresets.json`, `gcc-arm-none-eabi.cmake` (variável `ARM_TOOLCHAIN_DIR`) e `.vscode/*`. Ajuste-os em outra máquina.
- Extensões do VS Code: CMake Tools e C/C++ (instaladas); Cortex-Debug (recomendada, opcional).
- **Renode 1.17.0 portable** em `C:\Users\maran\AppData\Local\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe`. Esse é o usado; ele não está no PATH, e o caminho está fixo em `.vscode/tasks.json`. O Renode 1.16.0 (winget, `C:\Program Files\Renode\bin\Renode.exe`) também está instalado, mas **não carrega** o `nucleog474re-1.17.repl`.
- O `.repl` baixa o SVD por URL (precisa de rede) e usa `scripts/pydev/*.py` da instalação do Renode.
- **O Renode não aceita espaços em caminhos literais** (`@...`), nem entre aspas, e o caminho do projeto tem espaços. Rode-o a partir da pasta do projeto, com caminhos **relativos**. O `$ORIGIN` dentro do `.resc` funciona mesmo com espaços.
- O GDB do MSYS2 falha ao conectar em `localhost:3333` (erro 138). Use **`127.0.0.1:3333`**.
- Alternativa: STM32CubeIDE, importando o projeto pelo `.cproject`.

## Como compilar e executar
**VS Code:** `Ctrl+Shift+B` (tarefa "Build (Debug)"). A depuração (F5, "Renode (cppdbg)" ou "Renode (Cortex-Debug)") sobe o Renode pela tarefa "Renode: iniciar emulação" e conecta o GDB em `127.0.0.1:3333`.

**Terminal (PowerShell):**
```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
cmake --preset debug
cmake --build --preset debug
```
A saída fica em `build/debug/`: `str-miros-stm32.elf`, `.hex`, `.bin` e `.map`.

**Renode manual** (a partir da pasta do projeto):
```powershell
& "$env:LOCALAPPDATA\Programs\renode-1.17.0\renode_1.17.0-portable\renode.exe" --console -e '$binpath=@build/debug/str-miros-stm32.elf; include @str-renode.resc'
```
Depois digite `start`, ou conecte o `gdb-multiarch` em `127.0.0.1:3333` e dê `continue`. Para rodar sem console, use `--disable-gui --plain -P 1234`: sem `--console`/`-P`, o Renode encerra quando a entrada padrão termina.

**CubeIDE:** gera `Debug/str-miros-cpp-stm32g474.elf` (`${ProjName}`), mas o `str-renode.resc` usa `Debug/str-miros-stm32.elf` por padrão. Sobrescreva `$binpath` ou renomeie o arquivo.

## Como testar
Teste automatizado no Renode (compila, executa N segundos simulados e verifica os resultados gravados pelo firmware em variáveis globais):
```powershell
powershell -ExecutionPolicy Bypass -File tests/run-phase1.ps1 -Preemptive 1
powershell -ExecutionPolicy Bypass -File tests/run-phase1.ps1 -Preemptive 0
```
- **Critérios:** build sem warnings, nenhuma asserção, CPU fora de handlers de falha, handshake ping/pong correto, `yield` progredindo, um evento por sinal com o waiter bloqueado, contexto da FPU preservado (`fpuErrors` = 0) e pilhas sem estouro.
- **Sensibilidade comprovada:** com o salvamento de s16–s31 removido do PendSV, o teste acusa centenas de erros de FPU.
- **Modo cooperativo:** o período do `ticker` atrasa até ~4% (o `OS_delay` é relativo e espera a thread atual ceder a CPU). É esperado e está tolerado pelo teste.
- O script gera os builds em `build/test-p0` e `build/test-p1`, com caminhos relativos e sem espaços, que é o que o Renode exige.

Fase 3: `powershell -ExecutionPolicy Bypass -File tests/run-phase3.ps1 -Seconds 10 [-Preemptive 0]`
- **Verifica (16):** progresso, ambos os produtores e consumidores ativos, itens íntegros, ordem FIFO por produtor, conservação (produzido − consumido = itens em trânsito, no máximo capacidade + 2), trocas de regime, ocupação máxima de 8, bloqueio com buffer cheio e vazio observado pelo supervisor (estado `Blocked`) e pilhas.
- **Sensibilidade comprovada:** com o `put()` sem bloquear quando cheio, o teste acusa perda de itens, desordem e falta de bloqueio.

Fase 4: `powershell -ExecutionPolicy Bypass -File tests/run-phase4.ps1 -Seconds 10 [-Policy EDF|RM|Both]`
- **EDF (19 verificações):** nenhuma perda; resposta máxima ≤ deadline; número de jobs em [⌊t/T⌋, ⌊t/T⌋+1] no instante do relatório (ativação sem deriva); CPU medida = C/T (±10%); a thread de fundo fica com a sobra (~37 ‰); o SoftTimer dispara a cada 1 s.
- **RM (controle negativo):** τ1 sem perdas e τ2 **com** perdas. O teste confirma que a detecção funciona e que a política compilada é outra.
- O PowerShell trata `@('x', $a + 4)` como `('x', $a) + 4`: use `@('x', ($a + 4))`. O `RenodeTest.psm1` rejeita esse formato.

Fase 5: `powershell -ExecutionPolicy Bypass -File tests/run-phase5.ps1 -Seconds 10 [-Mode NoPIP|PIP|Both]`
- **Sem PIP (11 verificações):** M começa com H bloqueada em todo período, o bloqueio de H passa de 60 ms (fica em cerca de 200 ms), H perde todos os deadlines e não há herança.
- **Com PIP (12 verificações):** L herda a urgência de H na seção crítica, M nunca começa com H bloqueada, o bloqueio de H fica em no máximo 60 ms e nenhuma tarefa perde deadline.

PIP em cadeia: `powershell -ExecutionPolicy Bypass -File tests/run-pip-chain.ps1 -Seconds 10` (13 verificações).
- **Sensibilidade comprovada:** sem a chamada `propagateInheritance` no `Mutex::lock()`, o teste acusa 0/10 heranças transitivas, interferência de X e H perdendo o deadline (resposta de 153 ms).

Fase 2 (trace): `powershell -ExecutionPolicy Bypass -File tests/run-phase2.ps1 -Seconds 15 [-App 1|3|4|5] [-Pip 0|1]`.
- Com a app 4: verifica também a ausência de `DEADLINE_MISS` e cerca de 37,5 jobs/s.
- Com a app 5 e PIP: verifica *inherit*/*restore* pareados e nenhum `DEADLINE_MISS`.
- Com a app 5 sem PIP: verifica `DEADLINE_MISS` de H e nenhuma herança.
- Sobe o Renode com a LPUART1 em TCP 19111 e usa `tools/sysview_capture.py` como host, em duas sessões seguidas: 2 s com `--hello uart` (`"SV"`) direto no Renode e depois a captura principal com `--hello ip` (32 bytes) passando pela ponte (porta `$Port+1`). A segunda testa a reconexão e precisa receber o `INIT` de novo. O cliente faz handshake, START, GET_NUMMODULES e GET_MODULE 0, como o SystemView.
- **Verifica:** nenhum OVERFLOW, as 7 tarefas presentes, `O=MiROS` e todos os eventos de API descritos em `SYSVIEW_MiROS.txt` (sem módulos), o SysTick a ~100 Hz, trocas de contexto, ready/bloqueio e eventos de API.
- O cliente reenvia o hello a cada 2 s, porque bytes recebidos antes de o alvo ligar a UART são perdidos. Ele também esvazia a conexão antes do hello e depois do STOP, porque o Renode retém bytes não lidos para o próximo cliente.

**Ver no SEGGER SystemView** (aplicativo instalado pelo usuário):
1. Rode o Renode (tarefa "Renode: iniciar emulação" ou o comando manual) e dê `start`.
2. Rode a ponte: `python tools/sysview_bridge.py` (ou a tarefa "SystemView: ponte para o Renode"). Ela escuta na porta 19112 e fala com o Renode na 19111.
   - **Por que a ponte:** o SystemView 4.10 lê o hello de 32 bytes com um único `recv()`, e o Renode entrega a resposta da UART fatiada ("Failed to receive target HELLO Message"). Mandar a resposta em rajada pelo firmware **não** resolve (0/20 num teste). A ponte junta a resposta e, ao desconectar, envia STOP e fecha a conexão de forma ordenada. Um RST do SystemView faz o Renode parar de escutar na 19111.
   - No modo IP, o SystemView manda cada comando **precedido do tamanho** (`01 01` = START, `02 80 00` = GET_MODULE 0). A ponte remove esse prefixo, porque o alvo fala o protocolo da UART e leria o `02` como STOP (a gravação parava depois de ~30 ms). No modo `ip`, o `sysview_capture.py` também manda os comandos com prefixo. `sysview_bridge.py -v` mostra os comandos recebidos.
3. No SystemView, vá em *Target → Recorder Configuration → IP*, endereço `127.0.0.1`, porta **`19112`**, e depois em *Start Recording*.
3. Na placa real (quando houver): recorder **UART**, a porta COM do ST-LINK, a 921 600 baud.

## Regras e cuidados
- Não editar `Drivers/`. Não regenerar o código pelo CubeMX (não há `.ioc`, e a geração sobrescreveria a tabela de vetores em C++ e o `startup` modificado).
- FPU nas threads é permitida: o PendSV salva o contexto estendido. Se alterar o PendSV, rode o teste da Fase 1 (fpuA/fpuB).
- Folga de pilha medida (Debug -O0): mínimo de 69 palavras livres com o trace ligado (91 sem), com pilhas de 128 e 256. As ISRs usam a MSP, não a pilha das threads.
- Nova ISR de aplicação: chame `rtos::trace::isrEnter()`/`isrExit()` nela, para aparecer no trace. Novo evento de API: acrescente-o a `trace::Api` e `API_COUNT`, a `tools/SYSVIEW_MiROS.txt` (ID 32 + Api) e a `API_COUNT` em `sysview_capture.py`. Depois reinstale o arquivo de descrição (`tools/install-sysview-description.ps1`) e atualize o número de IDs esperado em `run-phase2.ps1`.
  - **Não** volte a usar `SEGGER_SYSVIEW_RegisterModule`. O SystemView 4.10b pede as descrições de módulo sem parar e nunca as aplica (os eventos ficam como "Function #5xx"), seja com uma descrição longa (> 128 caracteres) ou com três módulos curtos.
- Chamadas bloqueantes (`OS_delay`, `OS_yield`, `Semaphore::wait`) não podem vir de ISR, da idle nem com interrupções desabilitadas. Todas têm `Q_REQUIRE`. `OS_delay(0)` é rejeitado.
- `Semaphore::signal()` e `tryWait()` podem ser chamados de ISR.
- Git: branch `main`, autor "GuiMarangoni" (configurado só neste repo).
  - Remoto `origin` = **https://github.com/GuiMarangoni/Projeto-Final-STR**, um repositório **privado** criado em 25/11/2026 com o `gh` (conta GuiMarangoni já autenticada).
  - Para a entrega oficial, o enunciado cita a plataforma da disciplina (`codigos.ufsc.br`). Se for exigida, adicione-a como um segundo remoto.
  - **Sem commits ou pushes sem autorização do usuário.**
  - Nunca versionar binários (.elf/.hex/.bin/.o/build/): o enunciado tira 2 pontos.
- Atualizar `PROJECT_STATUS.md` e `CHANGELOG.md` a cada mudança relevante.
- O enunciado exige declarar o uso de IA generativa (modelo e como foi usada) no README. Os autores precisam saber explicar todo o código.

## Convenções
- Kernel em `namespace rtos`, nomes no estilo MiROS (`OS_xxx`) para a API e classes (`Thread`, `Semaphore`) para as abstrações.
- Comentários em inglês no kernel original e em português nas adições do aluno. Indentação mista de tabs e espaços (herdada); siga o estilo do arquivo que estiver editando.
- Asserções via `qassert.h` (`Q_REQUIRE`, `Q_ERROR`, `Q_DEFINE_THIS_FILE`).
