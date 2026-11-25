# CHANGELOG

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
