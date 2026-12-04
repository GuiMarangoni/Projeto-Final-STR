# CHANGELOG

## 2026-11-25 — Conexão com o aplicativo SystemView (gravador IP)
### Corrigido
- O SystemView 4.10b falhava com *Failed to receive target HELLO Message*. No modo IP, ele envia um hello de 32 bytes (`"SEGGER SystemView V4.10.02"` + zeros), e o `SEGGER_SYSVIEW_REC.c` só reconhece o `"SV"` curto. Diagnosticado com um proxy TCP que registrou o tráfego.
- O `SEGGER_SYSVIEW_REC.c` só aceitava um handshake por boot, e uma segunda conexão falhava até reiniciar o Renode.

### Alterado
- `Core/Trace/sysview_uart.cpp`: máquina de estados de handshake própria. Aceita os hellos curto (UART) e longo (IP) e responde no mesmo formato. Reconexão: novo hello → `SEGGER_SYSVIEW_Stop()` + descarte do buffer. Depois do `STOP`, não transmite até um novo hello.
- `CMakeLists.txt`: `SEGGER_SYSVIEW_REC.c` deixa de ser compilado. `ThirdParty/` continua sem edição.
- `tools/sysview_capture.py`: opção `--hello ip|uart` (padrão `ip`); esvazia a conexão antes do hello e depois do STOP.
- `tests/run-phase2.ps1`: duas sessões, com as verificações de handshake e de `INIT` reenviado na reconexão. A 1ª usa o hello UART direto no Renode; a 2ª usa o hello IP e passa pela ponte. Resultados: app 5 com 16/16 OK, app 1 com 13/13 OK; Fase 1 com 14/14 OK.

### Adicionado
- `tools/sysview_bridge.py`: ponte SystemView (porta 19112) ↔ Renode (19111). Mesmo com o hello certo, o SystemView 4.10 ainda falhava: ele lê a resposta de 32 bytes com um único `recv()`, e o Renode a entrega fatiada (o proxy registrou `"S"` e depois 31 bytes).
  - Enviar a resposta em rajada pelo firmware não resolveu (0/20 num teste que imita o SystemView); com a ponte, 20/20.
  - A ponte também envia STOP e fecha a conexão de forma ordenada ao desconectar. Um RST do SystemView fazia o Renode parar de escutar na porta 19111.
- `.vscode/tasks.json`: tarefa "SystemView: ponte para o Renode".
- Com a ponte, o SystemView conectou, mas a gravação parava depois de ~30 ms. No modo IP, cada comando vem precedido do tamanho (`01 01` = START, `02 80 00` = GET_MODULE 0), e o alvo lia o `02` como STOP.
  - A ponte agora remove o prefixo; a opção `-v` registra os comandos.
  - O `sysview_capture.py --hello ip` passou a enviar os comandos com prefixo, como o SystemView. Os testes anteriores não pegavam o problema porque o cliente mandava os comandos sem prefixo. Com o protocolo real: app 5 com 16/16 OK, app 1 com 13/13 OK.
- Nomes dos eventos de API no SystemView: a descrição do módulo "MiROS" (~330 caracteres) era truncada em `SEGGER_SYSVIEW_MAX_STRING_LEN` (128), e o SystemView mostrava os eventos 5..10 (Job, Mutex, PIP) como "Function #5xx".
  - Aumentar o limite para 384 não funcionou: o SystemView 4.10 recebia a descrição longa e a pedia de novo sem parar (um "Module Description" a cada ~50 ms).
  - Dividir a API em três módulos menores também não resolveu. Pela ponte com `-v`, o SystemView 4.10b pedia os 3 módulos ~9 vezes/s (414 ciclos em 45 s), recebia as respostas e nunca as aplicava.
  - **Solução adotada, igual às integrações de RTOS da SEGGER (ex.: FreeRTOS):** os eventos de API usam os IDs absolutos **32 + trace::Api** (32..42), sem módulos. Os nomes vêm de `tools/SYSVIEW_MiROS.txt`, que o SystemView carrega pela descrição do sistema (`O=MiROS`).
    - `tools/install-sysview-description.ps1` copia o arquivo para `C:\Program Files\SEGGER\SystemView\Description` (pede UAC).
    - O limite de string voltou ao padrão (128).
  - `sysview_capture.py`: os eventos de API são os IDs 32..42.
  - `run-phase2.ps1`: verifica `O=MiROS`, os 11 IDs no arquivo de descrição, todo evento de API observado descrito e nenhum módulo registrado. Resultados: apps 5 (16/16), 4 (15/15) e 1 (13/13).
- `README.md` §9.2: o desenho da linha do tempo da inversão de prioridade passa a dizer que usa instantes e deadlines **absolutos** (H = fase 10 + D 100 = 110 ms; M = 20 + 300 = 320 ms; L = 1000 ms), para não parecer divergir dos D = 100 e 300 ms da tabela da Seção 7.3. Os valores do desenho já estavam corretos.
- `README.md` §10 (Limitações): o item "Placa física não testada" virou "Somente no Renode" (por definição do professor) e o item "Aplicativo SystemView não conferido" foi removido, porque o aplicativo foi conferido e as capturas estão na Seção 9.
- `README.md` §4.2 e §4.4: os dois diagramas Mermaid davam erro de sintaxe no GitHub ("Unable to render rich display"). Causas: `::` no texto das transições (`Thread::start()`, `Semaphore::wait()`, `Mutex::lock()`) e `;` no texto das mensagens do diagrama de sequência, que o Mermaid trata como fim de comando. Trocados por `.` e por vírgula/"então".
- `README.md`: removida a seção "Resumo dos testes automatizados" (as demais foram renumeradas: Limitações = 10, Uso de IA generativa = 11, Licenças = 12) e o item "Responsabilidade da equipe" inteiro da seção de IA (marcador a completar e frase sobre as diretrizes).
- `README.md`: nome do autor (Guilherme Marangoni Radigonda). O aviso de validação agora registra que o projeto roda e é avaliado somente no Renode, por definição do professor, sem a placa física. `PROJECT_STATUS.md` e `CLAUDE.md` deixam de listar o teste na placa como pendência.
- `README.md` §9.2 e §9.3: capturas do SystemView da Fase 5 sem PIP (`docs/img/fase5-sem-pip-systemview.png`) e da herança transitiva (`docs/img/cadeia-pip-systemview.png`). Sem PIP, o `Sem_wait` de H retorna depois de 200,26 ms e há um `DEADLINE_MISS` por período (resposta ≈ 207,4 ms), sem herança. Na cadeia, o lock de H gera `PIP_inherit` em M e depois em L, X só roda 43,9 ms depois de ficar pronta e não há `DEADLINE_MISS`. Com isso, todas as capturas da Seção 9 estão no README.
- `README.md` §9.1: capturas do SystemView do EDF e do RM (`docs/img/fase4-edf-systemview.png`, `docs/img/fase4-rm-systemview.png`). No EDF, nenhum `DEADLINE_MISS`. No RM, dois por hiperperíodo em τ2 (resposta de ≈ 85,2 ms) e um em τ3. A carga por tarefa é a mesma nas duas políticas.
- `README.md` §9.2: primeira captura do SystemView (Fase 5 com PIP), em `docs/img/fase5-com-pip-systemview.png`, com a leitura dos valores. O bloqueio de H é de 50,22 ms e a resposta, de 57,30 ms, coerentes com as medições do firmware.

## 2026-11-25 — Repositório remoto
- Criado o repositório privado https://github.com/GuiMarangoni/Projeto-Final-STR (remoto `origin`) e enviado o histórico completo.
- `CLAUDE.md`: seção de Git atualizada com o remoto.

## 2026-11-25 — README técnico
### Adicionado
- `README.md`: estado por fase, compilação e testes, arquitetura em camadas, TCB e máquina de estados, diagrama da pilha e da troca de contexto (PendSV/FPU), semáforo e FIFO, modelo de temporização independente e EDF/RM, modelagem do PIP (herança de deadline, transitiva), instrumentação SystemView, análise das linhas do tempo (EDF × RM; inversão sem e com PIP; cadeia transitiva), resumo dos testes, limitações, declaração de uso de IA generativa e licenças.

## 2026-11-25 — Teste de herança transitiva (PIP em cadeia)
### Adicionado
- `Core/App/app_phase6.cpp` (`MIROS_APP=6`): cadeia H → B → M → A → L com o interferente X; verifica a herança direta e a transitiva, a restauração em cada `unlock` e a herança mantida enquanto um mutex aninhado continua retido.
- `tests/run-pip-chain.ps1`: 13 verificações; teste negativo documentado (sem `propagateInheritance`, falha).

### Alterado
- `Core/Inc/app.h` e `CMakeLists.txt`: documentam a app 6.
- Nenhuma alteração no kernel (`miros.cpp` idêntico ao commit `64077b3`).

## 2026-11-25 — Fase 5: protocolo de herança de prioridade (PIP)
### Adicionado
- `rtos::Mutex`: PIP integrado ao kernel. No EDF, a herança é de deadline (no RM, de período), transitiva pela cadeia de donos, com fila de espera ordenada por urgência, entrega direta no `unlock` e restauração considerando os mutexes que a thread ainda detém. Também há `tryLock()`.
- Urgência efetiva por thread (`effRt_`, `effDeadline_`, `effPeriod_`, `inheriting_`), separada da base; `Thread::effective*()` e `isInheriting()`.
- Eventos de trace `Mutex_lock`, `Mutex_unlock`, `PIP_inherit` e `PIP_restore` (com o nome da tarefa via `%t`).
- `Core/App/app_phase5.cpp`: cenário H/M/L; `MIROS_PIP` = 1 (mutex) ou 0 (semáforo binário).
- `tests/run-phase5.ps1`: testes sem PIP (11 verificações) e com PIP (12).

### Alterado
- `Core/Src/miros.cpp`: `moreUrgent`, `pickRealTime`, `wake` e `rtMask_` passam a usar a urgência efetiva; `setRealTime`/`setDeadline` recalculam a efetiva.
- `CMakeLists.txt`: `MIROS_APP` passa a ter padrão 5; nova opção `MIROS_PIP`.
- `tests/run-phase2.ps1`: `-App 5 -Pip 0|1` (verifica herança pareada ou `DEADLINE_MISS`).

### Corrigido
- Eventos `PIP_restore` falsos no trace quando o `PeriodicTask` trocava o deadline base (a herança agora é marcada explicitamente).

## 2026-11-25 — Fase 4: tarefas periódicas e escalonador EDF
### Adicionado
- **Base de tempo por software:** fila de temporizadores (`TimerNode`) ordenada por instante absoluto, disparada por `OS_tickIsr()`; `OS_sleepUntil()`; comparação de tempo tolerante ao *wrap*.
- **Escalonador de tempo real:** EDF (padrão) ou RM (`MIROS_SCHED_EDF=0`), com precedência sobre as threads comuns (que continuam em round-robin); preempção imediata quando a thread acordada é mais urgente.
- `rtos::PeriodicTask`: *run-to-completion*, ativação absoluta, deadline relativo, *offset* e estatísticas (jobs, perdas, resposta máxima, atraso máximo).
- `rtos::SoftTimer`: temporizador de software (único ou periódico) com callback na ISR do tick.
- Tempo de CPU por thread (`Thread::cpuCycles`), `OS_getCycles()` e `OS_cyclesPerTick()`.
- `Thread::start(handler(void*), arg, ...)`: argumento entregue em R0.
- Eventos de trace `Job` (com o tempo de resposta no retorno) e `DEADLINE_MISS`; no SystemView, o campo de prioridade mostra o período das tarefas de tempo real.
- `Core/App/app_phase4.cpp`: τ1/τ2/τ3 (U = 96,25%), mais as threads `background` e `reporter` (acordada por `SoftTimer`).
- `tests/run-phase4.ps1`: testes de EDF (19 verificações) e RM (8, controle negativo).

### Alterado
- `Core/Src/miros.cpp`: o `OS_delay` passou a usar a fila de temporizadores (antes, cada tick varria todas as threads). O antigo campo `timeout_` foi substituído por `sleepTimer_`. O escalonador foi reescrito.
- `Core/Inc/miros_port.h` e `Core/Src/miros_port_cm4f.cpp`: `initStackFrame(top, entry, arg)` e relógio sub-tick (`cyclesPerTick`, `subTickCycles`, `tickPending`).
- `CMakeLists.txt`: `MIROS_APP` passa a ter padrão 4; nova opção `MIROS_SCHED_EDF`.
- `tests/run-phase2.ps1`: aceita `-App 4` (verifica a ausência de `DEADLINE_MISS` e a taxa de jobs).
- `tests/RenodeTest.psm1`: valida o formato `@('símbolo', offset)`.

## 2026-11-25 — Fase 3: produtor/consumidor
### Adicionado
- `Core/Inc/bounded_fifo.h`: `rtos::BoundedFifo<T, N>`, buffer circular com os semáforos notFull, notEmpty e mutex; `nameForTrace()`.
- `Core/App/app_phase3.cpp`: 2 produtores, 2 consumidores e um supervisor; regimes cheio/vazio a cada 2 s; verificação de ordem, integridade e conservação dos itens.
- `Core/Inc/app.h` e a opção `MIROS_APP` do CMake (padrão 3): seleção da aplicação de demonstração.
- `rtos::trace::nameResource()`: nomes de objetos no SystemView (reenviados a cada START).
- `tools/sysview_capture.py`: decodifica `NAME_RESOURCE`.
- `tests/RenodeTest.psm1`: funções comuns dos testes (build, Renode, leitura de variáveis, relatório).
- `tests/run-phase3.ps1`: teste automatizado da Fase 3 (16 verificações).

### Alterado
- `Core/Src/main.cpp` → `Core/App/app_phase1.cpp` (`git mv`): a demo da Fase 1 virou `app::start()` com `MIROS_APP=1`. O novo `main.cpp` só faz `OS_init` → `app::start` → `OS_run`.
- `tests/run-phase1.ps1`: usa `RenodeTest.psm1` (mesmas verificações) e `MIROS_APP=1`.
- `tests/run-phase2.ps1`: usa `RenodeTest.psm1`; parâmetro `-App 1|3`; com a app 3, verifica os nomes dos semáforos.
- `CMakeLists.txt`: inclui `Core/App/*.cpp` e a opção `MIROS_APP`.

## 2026-11-25 — Fase 2: trace com SEGGER SystemView via UART
### Adicionado
- `ThirdParty/SEGGER/`: fontes oficiais SystemView V4.12.0 e RTT V8.58.0 (GitHub SEGGERMicro, licença tipo BSD), só os arquivos necessários.
- `Core/Inc/miros_trace.h`: *hooks* de trace do kernel (inline vazios com `MIROS_TRACE=0`).
- `Core/Trace/miros_trace_sysview.cpp`: integração com o SystemView (tarefas, ready/bloqueio, troca de contexto, idle, ISR, módulo de API "MiROS", timestamp via SysTick).
- `Core/Trace/sysview_uart.{h,cpp}`: transporte pela LPUART1 (PA2/PA3, 921 600 baud, protocolo REC, interrupção por byte, retenção de comandos estendidos).
- `Core/Trace/SEGGER_*_Conf.h`, `Global.h`: configuração (buffer de 8 KB, *lock* por PRIMASK, sem assembly do RTT).
- `Core/Inc/bsp.h`: `bsp::SYSCLK_HZ`.
- `rtos::Thread::name()`, `stack()`, `OS_threadCount()` e `OS_threadAt()`; parâmetro `name` em `Thread::start`.
- `tools/sysview_capture.py`: cliente host do protocolo SystemView (captura e decodificação).
- `tests/run-phase2.ps1`: teste automatizado da Fase 2 (11 verificações).

### Alterado
- `Core/Src/miros.cpp`: chamadas aos *hooks* de trace; `miros_onContextSwitch()` (C) chamada pelo PendSV.
- `Core/Src/miros_port_cm4f.cpp`: o PendSV chama `miros_onContextSwitch` antes de restaurar a próxima thread.
- `Core/Src/stm32g4xx_it.cpp`: `SysTick_Handler` com `trace::isrEnter/isrExit` (depois de `HAL_IncTick`); *aliases* fracos das IRQs com linkage C, para que uma definição forte os substitua.
- `Core/Src/bsp.cpp`: usa `bsp::SYSCLK_HZ`.
- `Core/Src/main.cpp`: nomes das threads.
- `CMakeLists.txt`: opção `MIROS_TRACE` (ON), fontes e includes da SEGGER (com `-w` só no código de terceiros).
- `str-renode.resc`: LPUART1 exposta em TCP (`$sysviewPort`, padrão 19111).
- `tests/run-phase1.ps1`: variável `$args` renomeada para `$renodeArgs`.

## 2026-11-25 — Fase 1: concorrência cooperativa e semáforo
### Adicionado
- `rtos::Thread` (TCB como classe, `enum class ThreadState`, pilha em `std::span`, `stackFreeWords()`).
- `rtos::Semaphore`: contador com fila FIFO de bloqueio (sem espera ativa); `wait`, `tryWait` e `signal` (este último pode ser chamado de ISR).
- `rtos::OS_yield()`, `OS_getTicks()` e `OS_tickIsr()` (rotina genérica de tick).
- `MIROS_PREEMPTIVE` (macro e cache do CMake): preempção por tick opcional.
- `Core/Inc/miros_port.h` e `Core/Src/miros_port_cm4f.cpp`: *port* Cortex-M4F. O `PendSV_Handler` passa a ser `extern "C"` + `naked`; threads rodam na PSP; o contexto da FPU (s16–s31 + EXC_RETURN por thread) é salvo e o LR inicial aponta para uma armadilha de retorno.
- `Core/Src/bsp.cpp`: clock, SysTick, idle e `Q_onAssert` (grava `Q_assertModule`/`Q_assertLine`).
- `tests/run-phase1.ps1`: teste automatizado no Renode (14 verificações).

### Alterado
- `Core/Inc/miros.h` e `Core/Src/miros.cpp`: reescritos como núcleo portátil (a API antiga `OSThread`/`OSThread_start` foi substituída).
- `Core/Src/main.cpp`: a demo dos 3 contadores foi substituída pela demo/validação da Fase 1.
- `Core/Inc/stm32g4xx_it.h`: `extern "C"` reativado nos handlers.
- `Core/Src/stm32g4xx_it.cpp`: `SysTick_Handler` chama `rtos::OS_tickIsr()`.
- `CMakeLists.txt`: opção `MIROS_PREEMPTIVE`.
- `.gitignore`: ignora binários (.elf/.hex/.bin/.o/.map/.su), `target/` e os logs rotacionados do Renode; versiona `.vscode/extensions.json`.

### Corrigido
- `OS_delay(0)` agora é rejeitado por asserção; `NDBEBUG` → `NDEBUG` em `OS_onIdle`; `<cstdint>` incluído em `miros.h`.

## 2026-11-25 — Repositório git
- `git init` (branch `main`) e commit inicial `294c05f`.

## 2026-11-25 — Renode 1.17 e correção do clock
### Corrigido
- `Core/Src/miros.cpp`:
  - `SystemClock_Config()` agora liga o clock do PWR (`__HAL_RCC_PWR_CLK_ENABLE()`) antes de configurar a tensão; sem isso, o modo boost não era aplicado na placa.
  - `OS_onStartup()` programa o SysTick a partir da nova constante `SYSCLK_HZ` = 170 MHz, em vez de `SystemCoreClockUpdate()`. No Renode, a chamada antiga calculava 31 250 Hz e o tick saía ~4 800× mais rápido.

### Adicionado
- `nucleog474re-1.17.repl`: descrição da placa para o Renode 1.17 (arquivo fornecido em `Arquivos para RENODE-20261113`).

### Alterado
- `str-renode.resc`: substituído pela versão fornecida, com dois ajustes:
  - nova variável `$repl` (padrão `nucleog474re-1.17.repl`);
  - `LogFunctionNames` comentado, porque deixava a emulação muito lenta.
- `nucleog474re.repl`: recopiado da pasta fornecida (conteúdo idêntico).
- `.vscode/tasks.json`: a tarefa do Renode usa o Renode 1.17 portable e caminhos relativos (o Renode não aceita espaços em caminhos).
- `.vscode/launch.json`: GDB em `127.0.0.1:3333` (`localhost` falha com o GDB do MSYS2).
- `.gitignore`: ignora `str-miros-renode.log`.

### Ambiente
- Renode 1.17.0 portable (release oficial no GitHub) em `%LOCALAPPDATA%\Programs\renode-1.17.0`.
- Renode 1.16.0 (winget) também instalado.

## 2026-11-25 — Build CMake e VS Code
### Adicionado
- `CMakeLists.txt`: build equivalente à configuração Debug do `.cproject` (C11, C++20, Cortex-M4F hard-float, `-O0 -g3`, nano/nosys specs, linker `STM32G474RETX_FLASH.ld`). Gera `str-miros-stm32.elf`/`.hex`/`.bin`/`.map`.
- `CMakePresets.json`: presets `debug` e `release` (Ninja, saída em `build/<preset>`).
- `gcc-arm-none-eabi.cmake`: arquivo de toolchain (padrão `C:/msys64/ucrt64/bin`).
- `.vscode/settings.json`, `tasks.json` (Build, Clean, Renode), `launch.json` (cppdbg e Cortex-Debug via GDB em `localhost:3333`), `extensions.json`.

### Ambiente
- Instalados via MSYS2 (ucrt64): arm-none-eabi gcc 16.1/newlib/binutils, cmake, ninja e gdb-multiarch.

### Alterado
- `CLAUDE.md` e `PROJECT_STATUS.md` atualizados. Nenhum arquivo-fonte, `.cproject` ou script do Renode foi modificado.

## 2026-11-25
### Adicionado
- `CLAUDE.md`: objetivo, arquitetura, build, execução e regras do projeto.
- `PROJECT_STATUS.md`: diagnóstico inicial, mapa de funcionalidades e problemas conhecidos.
- `CHANGELOG.md`: este arquivo.

### Alterado
- Nenhum arquivo de código ou configuração foi alterado.
