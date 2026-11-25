# PROJECT_STATUS — str-miros-stm32

_Última atualização: 25/11/2026 (Renode 1.17 + correção do clock; demo validada em emulação)_

## Estado atual
O kernel MiROS (round-robin + delays) e a aplicação de demonstração com 3 threads **compilam sem warnings** (GCC 16.1, CMake) e **rodam corretamente no Renode 1.17.0**. As taxas dos contadores batem exatamente com os períodos programados, e a depuração via GDB (breakpoints, leitura de variáveis) funciona. O projeto **não foi testado na placa física**.

## Funcionalidades
| Funcionalidade | Arquivos | Estado |
|---|---|---|
| Criação de threads com frame inicial na pilha + preenchimento 0xDEADBEEF | miros.cpp `OSThread_start` | Implementada, verificada no Renode |
| Troca de contexto via PendSV (r4–r11, MSP) | miros.cpp `PendSV_Handler` | Implementada, verificada no Renode |
| Escalonador round-robin com bitmask de prontas + idle thread | miros.cpp `OS_sched`, `OS_init` | Implementada, verificada no Renode |
| Tick do sistema / timeouts / `OS_delay` | miros.cpp `OS_tick`/`OS_delay`, stm32g4xx_it.cpp `SysTick_Handler` | Implementada, verificada (100 Hz exatos) |
| Clock 170 MHz (HSI+PLL) + SysTick 100 Hz | miros.cpp `SystemClock_Config`/`OS_onStartup` | Corrigido em 25/11 (ver CHANGELOG). Verificado no Renode; não verificado na placa |
| Tabela de vetores em C++ | stm32g4xx_it.cpp | Implementada; 118 entradas, idêntica à do startup da ST |
| Idle com `__WFI` | miros.cpp `OS_onIdle` | Parcial: nunca ativa (ver B1) |
| Asserções → reset | miros.cpp `Q_onAssert`, qassert.h | Implementada (não exercitada) |
| Aplicação demo (3 contadores periódicos) | main.cpp | Implementada, verificada no Renode |
| Emulação Renode 1.17 + GDB :3333 | str-renode.resc, nucleog474re-1.17.repl, .vscode/ | Funcionando (teste por script e por GDB) |
| Prioridades, semáforos, mutex, filas, escalonamento RM/EDF | — | Não implementadas (não sei se são exigidas pelo enunciado) |

## Problemas conhecidos
- **A1 — resolvido em parte:** o clock do PWR agora é ligado em `SystemClock_Config`, então o modo boost passa a ser aplicado na placa real. Continua valendo que `HAL_Init()` não é chamado: `HAL_GetTick()` fica parado durante a configuração do clock, e o `HAL_InitTick` interno recebe uma prioridade inválida (o erro é ignorado). Os retornos de `HAL_RCC_*Config` também são ignorados. No Renode, `HAL_RCC_ClockConfig` retorna erro, porque a latência da flash não é emulada, mas isso não afeta a demo.
- **Clock na emulação — resolvido:** o SysTick usa a constante `SYSCLK_HZ` = 170 MHz. **Atenção:** na placa, se a configuração do PLL falhar, o tick ficaria errado sem aviso (não há verificação).
- **M1 (MÉDIO) — contornado:** a CubeIDE gera `Debug/str-miros-cpp-stm32g474.elf`, mas o `.resc` usa `Debug/str-miros-stm32.elf` como padrão. O CMake gera `build/debug/str-miros-stm32.elf`, e o VS Code passa esse caminho em `$binpath`.
- **M2 (MÉDIO, risco):** a ABI é hard-float, mas o PendSV não salva o contexto da FPU. O ELF atual tem 0 instruções de FPU. Não use `float` nas threads.
- **M3 (MÉDIO):** pilhas de 40 palavras compartilhadas com as ISRs. **Medido no Renode (-O0):** pico de 28 de 39 palavras nas threads blinky (11 livres, 44 B) e 17 de 39 na idle.
- **M4 (MÉDIO):** `OS_delay(0)` bloqueia a thread para sempre (falta `Q_REQUIRE(ticks > 0)`).
- **Renode/ambiente:** o Renode não aceita espaços em caminhos literais (use caminhos relativos a partir da pasta do projeto). O GDB do MSYS2 não conecta em `localhost` (use `127.0.0.1`).
- **B1 (BAIXO):** erro de digitação `#ifdef NDBEBUG` em `OS_onIdle`, então o `__WFI` nunca é usado.
- **B2 (BAIXO):** `miros.h` usa `uint32_t`/`uint16_t` sem `#include <cstdint>`.
- **B3 (BAIXO):** `.gitattributes.txt` não tem efeito (o nome correto seria `.gitattributes`).
- **B4 (BAIXO):** `.launch` contém caminhos absolutos de outra máquina (`/home/gian/...`).
- **B5 (BAIXO):** a pasta não é um repositório git.

## Testes realizados (25/11/2026)
- **Análise estática** completa dos fontes, linker scripts, `.cproject` e arquivos do Renode. As tabelas de vetores C++ e da ST são idênticas.
- **Build:** CMake/Ninja, GCC 16.1 → OK, 0 warnings (`-Wall`). Usa 6 KB de FLASH e 2,4 KB de RAM.
- **Renode 1.16 + `nucleog474re.repl`, antes da correção:** as threads rodavam, mas `SystemCoreClock` = 31 250 e o SysTick disparava ~476 mil vezes por segundo simulado. O sistema ficava saturado, e os contadores, desproporcionais.
- **Renode 1.16 + `nucleog474re-1.17.repl`:** não carrega (`Could not resolve type: 'Miscellaneous.STM32_RNG'`).
- **Renode 1.17.0 + `nucleog474re-1.17.repl`, após a correção, a partir da pasta do projeto:**

  | Variável | 3 s | 6 s | Esperado (6 s) |
  |---|---|---|---|
  | SystemCoreClock | 170000000 | — | 170 MHz |
  | uwTick | 300 | 600 | 600 |
  | conta0 (75 ticks) | 4 | 9 | 9 |
  | conta1 (33 ticks) | 10 | 19 | 19 |
  | conta2 (60 ticks) | 5 | 10 | 10 |

- **GDB (`gdb-multiarch` → `127.0.0.1:3333`):** breakpoint em `main.cpp:29` (`conta0++`), parando no 6º passe: `uwTick` = 375, `conta0` = 5, `conta1` = 12, `conta2` = 7, `OS_curr` = `&blinky1`, todos coerentes.
- **Não testado:** a placa física; a tarefa e o F5 do VS Code executados de dentro da IDE (os mesmos comandos foram testados pelo terminal).

## Dependências importantes
GNU Arm toolchain (MSYS2 ucrt64, GCC 16.1), CMake + Ninja, gdb-multiarch, Renode 1.17.0 portable, STM32G4 HAL/CMSIS (em `Drivers/`).

## Últimas alterações
- 25/11/2026: diagnóstico inicial; criados CLAUDE.md, PROJECT_STATUS.md e CHANGELOG.md.
- 25/11/2026: toolchain MSYS2 ucrt64; build CMake e configuração do VS Code.
- 25/11/2026: Renode 1.17.0; arquivos do professor integrados; clock do SysTick e clock do PWR corrigidos em `miros.cpp`.

## Requisitos do enunciado × estado atual (recebido em 25/11/2026)
Projeto: kernel determinístico em **C++20** para o STM32G474RE, evoluindo o MiROS em fases. Aplicação-alvo: controle de levitação pneumática. Fases 1 a 4 obrigatórias.

| Fase (peso) | Exigência | Estado atual |
|---|---|---|
| 1 (5%) | `yield()` cooperativo | **Falta** |
| 1 | `PendSV_Handler` com `extern "C"` + `naked` + `asm volatile` | **Falta**: hoje é naked, mas com linkage C++ (os vetores e o `.h` precisam mudar) |
| 1 | Thread e TCB como **classes** fortemente tipadas | **Falta**: hoje o TCB é `typedef struct` |
| 1 | Semáforo com contador + fila de bloqueio (sem espera ativa) | **Falta** |
| 1 | Rodar na placa sem HardFault/UsageFault | Roda no Renode; placa não testada |
| 2 (20%) | Trace (SystemView/Trace Compass/…) via memória, ITM ou UART; eventos de troca de contexto, ISRs, semáforos e chamadas de API; linha do tempo contínua no host | **Falta** (nenhuma instrumentação) |
| 3 (15%) | Produtor/consumidor em FIFO circular com semáforos (mutex + cheio + vazio), bloqueio passivo | **Falta** |
| 4 (20%) | Escalonador EDF, RM ou DM + tarefa periódica *run-to-completion*, **sem alocação dinâmica**, base de tempo **por software** (ticks/filas de timers), portátil | **Falta**: hoje é round-robin com `OS_delay` |
| 5 (20%) | PIP ou PCP no kernel; trace **sem** e **com** protocolo mostrando inversão de prioridade ilimitada e sua mitigação (3 tarefas) | **Falta** |
| Entrega | Repositório git **sem binários** (.hex/.bin/.elf/.o/build/), README técnico (arquitetura, diagramas de pilha/contexto, herança de prioridade, temporização, análise do trace), slides, **declaração de uso de IA generativa** (modelo e como foi usada) | README e git: **faltam**. `.gitignore` já ignora `build/` e `Debug/` |

**Riscos técnicos já identificados para as fases:**
- **FPU:** a aplicação de controle (levitação) tende a usar `float`, mas o PendSV atual não salva o contexto da FPU (s16–s31 e EXC_RETURN por thread). É preciso torná-lo *FPU-aware* antes das fases 3 e 4.
- **Pilhas de 40 palavras:** insuficientes para trace, FPU e tarefas reais. Precisam ser redimensionadas.
- **Trace × Renode:** o enunciado pede sincronia com a execução **física**. O Renode serve para desenvolvimento, mas a demonstração exige a placa.

## Decisões de projeto (25/11/2026)
- **Fase 4:** escalonador **EDF** (deadline absoluto; prioridade dinâmica).
- **Fase 5:** **PIP** adaptado ao EDF, ou seja, *herança de deadline*: quem detém o recurso herda o deadline mais próximo entre as tarefas bloqueadas nele.
- **Fase 2:** **SEGGER SystemView** ao vivo **via UART** (LPUART1, a porta virtual do ST-LINK na placa). No Renode, a UART será exposta ao host por socket (`CreateServerSocketTerminal`). Ainda falta confirmar que o SystemView aceita essa conexão (via recorder IP ou uma porta COM virtual).
- **Placa:** **não disponível.** Todo o desenvolvimento e a validação serão feitos no Renode. ⚠ O enunciado e a rubrica pedem execução na placa física (Fase 1, sincronia do trace na Fase 2, demonstração em sala). Será preciso conseguir uma placa antes da entrega.

## Próximas tarefas recomendadas
1. ~~Decidir escalonador, protocolo, trace e placa~~ (feito).
2. `git init` + commit do estado atual (com autorização).
3. Fase 1: classes Thread/TCB, `extern "C"` no PendSV, `yield()`, semáforo, PendSV com suporte a FPU, correções M4/B1/B2.
