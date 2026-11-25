# CLAUDE.md — str-miros-stm32

## Objetivo
Projeto final da disciplina de Sistemas de Tempo Real (UFSC): port em C++ do **MiROS** (MInimal Real-time OS, Miro Samek, GPL-3.0) para o **STM32G474RE** (Nucleo-G474RE, Cortex-M4F), executado na placa real ou no emulador **Renode**.

## Tecnologias
- C++20 (código do RTOS e da aplicação) + C11 (HAL/CMSIS/sistema) + assembly GNU (startup)
- Build: **CMake + Ninja** (`CMakeLists.txt`, `CMakePresets.json`, `gcc-arm-none-eabi.cmake`), usado no VS Code. O projeto STM32CubeIDE (`.project`, `.cproject`) continua válido em paralelo; ao mudar opções de compilação, mantenha os dois coerentes.
- Toolchain GNU Arm (`arm-none-eabi-gcc/g++`), FPU `fpv4-sp-d16`, ABI **hard-float**
- STM32G4 HAL (só os módulos GPIO, EXTI, DMA, RCC, FLASH, PWR, CORTEX habilitados em `stm32g4xx_hal_conf.h`)
- Renode **1.17.0** (`str-renode.resc` + `nucleog474re-1.17.repl`), servidor GDB na porta 3333. O `nucleog474re.repl` antigo serve para o Renode 1.16.

## Arquitetura
- `Core/Src/miros.cpp` — kernel (namespace `rtos`): TCB `OSThread`, `OS_init`, `OS_sched` (**round-robin** entre threads prontas, bitmask `OS_readySet`), `OS_tick` (timeouts), `OS_delay`, `OSThread_start` (monta o frame inicial de exceção na pilha), `PendSV_Handler` em assembly *naked* (troca de contexto r4–r11). Também contém os callbacks da "BSP": `SystemClock_Config` (liga o clock do PWR e configura HSI→PLL 170 MHz), `OS_onStartup` (SysTick a `TICKS_PER_SEC` = 100 Hz, calculado a partir da constante `SYSCLK_HZ` = 170 MHz e **não** de `SystemCoreClockUpdate()`, porque no Renode o RCC é um stub e o valor lido sai errado), `OS_onIdle`, `Q_onAssert` (reset).
- `Core/Inc/miros.h` — API do kernel.
- `Core/Src/main.cpp` — aplicação: 3 threads (`blinky1..3`) que incrementam `conta0..2` e chamam `OS_delay` com períodos de 750 ms, 330 ms e 600 ms; pilhas de 40 palavras.
- `Core/Src/stm32g4xx_it.cpp` — handlers de exceção, `SysTick_Handler` (→ `HAL_IncTick`, `OS_tick`, `OS_sched`) e a **tabela de vetores em C++** (`vectors[]` na seção `.isr_vector`). A tabela do `startup_stm32g474retx.s` está **comentada de propósito**; a de C++ é a usada.
- Os handlers têm **linkage C++** (o `extern "C"` de `stm32g4xx_it.h` está comentado). Isso funciona porque a tabela de vetores é montada em C++. Não reative `extern "C"` sem também ajustar `PendSV_Handler` em `miros.cpp`.
- O assembly do PendSV referencia símbolos *mangled* (`_ZN4rtos7OS_currE`, `_ZN4rtos7OS_nextE`). Renomear `OS_curr`/`OS_next` ou o namespace quebra a troca de contexto.
- Todas as threads e ISRs usam **MSP** (não há troca para PSP); as ISRs empilham na pilha da thread interrompida.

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
Não há testes automatizados. O build deve terminar sem warnings (estado atual: 0 warnings com `-Wall`, GCC 16.1). A validação em execução é feita no Renode, em tempo simulado: depois de `emulation RunFor "00:00:06"`, ler com `sysbus ReadDoubleWord` os endereços de `SystemCoreClock`, `uwTick` e `conta0..2` (use `arm-none-eabi-nm` para achá-los). Valores esperados em 6 s: `SystemCoreClock` = 170000000, `uwTick` = 600, `conta0` = 9, `conta1` = 19, `conta2` = 10. Desligue o `LogFunctionNames` nos testes, senão a emulação fica muito lenta.

## Regras e cuidados
- Não editar `Drivers/`. Não regenerar o código pelo CubeMX (não há `.ioc`, e a geração sobrescreveria a tabela de vetores em C++ e o `startup` modificado).
- Manter as threads **sem uso de FPU**: o PendSV não salva s16–s31 nem trata EXC_RETURN com FPU (a ABI é hard-float).
- Pilhas de thread com 40 palavras são apertadas, porque as ISRs usam a mesma pilha. Aumente-as se a thread fizer chamadas mais profundas.
- `OS_delay` não pode ser chamado da idle thread nem com `ticks == 0` (a thread bloquearia para sempre).
- Sem commits/pushes sem autorização do usuário. A pasta **não é um repositório git** (foi baixada como ZIP `-master`).
- Atualizar `PROJECT_STATUS.md` e `CHANGELOG.md` a cada mudança relevante.

## Convenções
- Kernel em `namespace rtos`, nomes no estilo MiROS (`OS_xxx`, `OSThread_xxx`).
- Comentários em inglês no kernel original e em português nas adições do aluno. Indentação mista de tabs e espaços (herdada); siga o estilo do arquivo que estiver editando.
- Asserções via `qassert.h` (`Q_REQUIRE`, `Q_ERROR`, `Q_DEFINE_THIS_FILE`).
