# CHANGELOG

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
