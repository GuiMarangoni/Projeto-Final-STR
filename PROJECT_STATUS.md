# PROJECT_STATUS — str-miros-stm32

_Última atualização: 25/11/2026 (Fase 1 implementada e validada no Renode; ainda não commitada)_

## Estado atual
A **Fase 1** está implementada: o TCB virou classe, há `yield()`, um semáforo com fila FIFO de bloqueio e um PendSV `extern "C"`/`naked` com suporte a FPU, com as threads rodando na PSP. O kernel foi dividido em núcleo portátil, *port* do Cortex-M4F e BSP. Tudo **compila sem warnings** e **passa no teste automatizado no Renode 1.17**, nos modos preemptivo e cooperativo. O projeto **não foi testado na placa física**, que não está disponível.

## Requisitos do enunciado × estado atual
Projeto: kernel determinístico em **C++20** para o STM32G474RE, evoluindo o MiROS em fases. Aplicação-alvo: controle de levitação pneumática. Fases 1 a 4 obrigatórias.

| Fase (peso) | Exigência | Estado |
|---|---|---|
| 1 (5%) | `yield()` cooperativo | **Feito** (`rtos::OS_yield`), verificado |
| 1 | `PendSV_Handler` com `extern "C"` + `naked` + `asm volatile` | **Feito** (`miros_port_cm4f.cpp`) |
| 1 | Thread e TCB como classes fortemente tipadas | **Feito** (`rtos::Thread`, `enum class ThreadState`, `std::span` para pilhas) |
| 1 | Semáforo com contador + fila de bloqueio (sem espera ativa) | **Feito** (`rtos::Semaphore`, fila FIFO intrusiva), verificado |
| 1 | Rodar na placa sem HardFault/UsageFault | Verificado só no Renode; **placa não testada** |
| 2 (20%) | Trace SystemView/Trace Compass via memória, ITM ou UART; eventos de troca de contexto, ISRs, semáforos e API; linha do tempo contínua | **Falta** |
| 3 (15%) | Produtor/consumidor em FIFO circular com semáforos (mutex + cheio + vazio), bloqueio passivo | **Falta** (o semáforo da Fase 1 já atende) |
| 4 (20%) | Escalonador EDF + tarefa periódica *run-to-completion*, sem alocação dinâmica, base de tempo por software, portátil | **Falta**. Base pronta: `OS_tickIsr()` genérico, núcleo separado do *port* |
| 5 (20%) | PIP (herança de deadline no EDF); trace sem e com protocolo (3 tarefas) | **Falta** |
| Entrega | Git sem binários, README técnico, slides, declaração de uso de IA generativa | Git: **feito** (local, `main`). README e slides: **faltam** |

## Decisões de projeto (25/11/2026)
- **Fase 4:** escalonador **EDF** (deadline absoluto; prioridade dinâmica).
- **Fase 5:** **PIP** adaptado ao EDF, ou seja, *herança de deadline*: quem detém o recurso herda o deadline mais próximo entre as tarefas bloqueadas nele.
- **Fase 2:** **SEGGER SystemView** ao vivo **via UART** (LPUART1, a porta virtual do ST-LINK na placa). No Renode, a UART será exposta ao host por socket (`CreateServerSocketTerminal`). Ainda falta confirmar que o SystemView aceita essa conexão (via recorder IP ou uma porta COM virtual).
- **Placa:** **não disponível.** Todo o desenvolvimento e a validação serão feitos no Renode. ⚠ O enunciado e a rubrica pedem execução na placa física (Fase 1, sincronia do trace na Fase 2, demonstração em sala). Será preciso conseguir uma placa antes da entrega.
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
| Clock 170 MHz + SysTick 100 Hz | bsp.cpp | Verificado no Renode; não na placa |
| Asserções (`Q_onAssert` grava módulo/linha; para em Debug) | bsp.cpp | Implementado (não exercitado) |
| Emulação Renode 1.17 + GDB :3333 + VS Code | str-renode.resc, .vscode/ | Funcionando |

## Problemas conhecidos
- **A1 (parcial):** `HAL_Init()` não é chamado: `HAL_GetTick()` fica parado durante a configuração do clock, e os retornos de `HAL_RCC_*Config` são ignorados. Na placa, se o PLL falhar, o tick fica errado sem aviso. No Renode, `HAL_RCC_ClockConfig` retorna erro (latência da flash não emulada), sem efeito na demo.
- **Cooperativo:** o período de tarefas com `OS_delay` atrasa (~4% na demo), porque o delay é relativo e espera a thread atual ceder. Esperado; a Fase 4 trará ativação periódica absoluta.
- **Round-robin:** `signal()` só troca de thread imediatamente se a CPU estiver na idle (não há prioridades). Será revisto no EDF.
- **M1 (contornado):** a CubeIDE gera `Debug/str-miros-cpp-stm32g474.elf`; o `.resc` usa `Debug/str-miros-stm32.elf` como padrão.
- **Renode/ambiente:** o Renode não aceita espaços em caminhos literais (use caminhos relativos a partir da pasta do projeto). O GDB do MSYS2 não conecta em `localhost` (use `127.0.0.1`).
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
  | Menor folga de pilha | 91 palavras | 91 palavras |

- **Teste negativo:** sem o salvamento de s16–s31 no PendSV, o teste acusou 588 erros de FPU, o que comprova a sensibilidade. O código foi restaurado e retestado.
- **Antes da Fase 1:** a demo dos 3 contadores bateu exatamente com os períodos no Renode 1.17, e a depuração por GDB (breakpoint, variáveis) funcionou.
- **Não testado:** a placa física; o F5 de dentro do VS Code.

## Dependências importantes
GNU Arm toolchain (MSYS2 ucrt64, GCC 16.1), CMake + Ninja, gdb-multiarch, Renode 1.17.0 portable, STM32G4 HAL/CMSIS (em `Drivers/`).

## Últimas alterações
- 25/11/2026: diagnóstico inicial; toolchain, CMake e VS Code; Renode 1.17; correção do clock.
- 25/11/2026: `git init` + commit inicial (`294c05f`).
- 25/11/2026: **Fase 1** (ver CHANGELOG): classes Thread/Semaphore, yield, PendSV extern "C" com FPU/PSP, separação núcleo/port/BSP, teste automatizado.

## Próximas tarefas recomendadas
1. Commit da Fase 1 (com autorização).
2. Fase 2: SystemView via UART. Primeiro, validar o canal Renode → SystemView no host.
3. Fase 3: produtor/consumidor (FIFO circular + 3 semáforos).
4. Fase 4: EDF + tarefas periódicas com ativação absoluta.
5. README técnico e declaração de uso de IA generativa.
