# PROJECT_STATUS — str-miros-stm32

_Última atualização: 25/11/2026 (Fase 2 implementada e validada no Renode; ainda não commitada)_

## Estado atual
- **Fase 1** commitada (`1e9dfdd`): o TCB virou classe, há `yield()`, um semáforo com fila FIFO e um PendSV `extern "C"`/`naked` com suporte a FPU (threads na PSP), com o kernel dividido em núcleo, *port* e BSP.
- **Fase 2** implementada: o kernel está instrumentado com SEGGER SystemView, e o trace é transmitido ao vivo pela LPUART1. No Renode a UART fica exposta em TCP (porta 19111), e o teste automatizado com um host próprio que fala o protocolo do SystemView passa: nenhuma perda, todas as tarefas, ISR do SysTick, trocas de contexto e eventos de API.
- **Pendências:**
  - **conferir a visualização no aplicativo SEGGER SystemView**, que ainda não está instalado e precisa ser instalado pelo usuário, porque exige aceitar a licença;
  - **testar na placa física**, que não está disponível.

## Requisitos do enunciado × estado atual
Projeto: kernel determinístico em **C++20** para o STM32G474RE, evoluindo o MiROS em fases. Aplicação-alvo: controle de levitação pneumática. Fases 1 a 4 obrigatórias.

| Fase (peso) | Exigência | Estado |
|---|---|---|
| 1 (5%) | `yield()` cooperativo | **Feito** (`rtos::OS_yield`), verificado |
| 1 | `PendSV_Handler` com `extern "C"` + `naked` + `asm volatile` | **Feito** (`miros_port_cm4f.cpp`) |
| 1 | Thread e TCB como classes fortemente tipadas | **Feito** (`rtos::Thread`, `enum class ThreadState`, `std::span` para pilhas) |
| 1 | Semáforo com contador + fila de bloqueio (sem espera ativa) | **Feito** (`rtos::Semaphore`, fila FIFO intrusiva), verificado |
| 1 | Rodar na placa sem HardFault/UsageFault | Verificado só no Renode; **placa não testada** |
| 2 (20%) | Trace SystemView/Trace Compass via memória, ITM ou UART; eventos de troca de contexto, ISRs, semáforos e API; linha do tempo contínua | **Feito** (SystemView via LPUART1), verificado no Renode com host próprio. **Falta** conferir no aplicativo SystemView e na placa |
| 3 (15%) | Produtor/consumidor em FIFO circular com semáforos (mutex + cheio + vazio), bloqueio passivo | **Falta** (o semáforo da Fase 1 já atende) |
| 4 (20%) | Escalonador EDF + tarefa periódica *run-to-completion*, sem alocação dinâmica, base de tempo por software, portátil | **Falta**. Base pronta: `OS_tickIsr()` genérico, núcleo separado do *port* |
| 5 (20%) | PIP (herança de deadline no EDF); trace sem e com protocolo (3 tarefas) | **Falta** |
| Entrega | Git sem binários, README técnico, slides, declaração de uso de IA generativa | Git: **feito** (local, `main`). README e slides: **faltam** |

## Decisões de projeto (25/11/2026)
- **Fase 4:** escalonador **EDF** (deadline absoluto; prioridade dinâmica).
- **Fase 5:** **PIP** adaptado ao EDF, ou seja, *herança de deadline*: quem detém o recurso herda o deadline mais próximo entre as tarefas bloqueadas nele.
- **Fase 2:** **SEGGER SystemView** ao vivo **via UART** (LPUART1, a porta virtual do ST-LINK na placa, a 921 600 baud). No Renode, a UART é exposta em TCP 19111 (`CreateServerSocketTerminal`). O gravador **IP** do SystemView usa o mesmo protocolo (`SEGGER_SYSVIEW_REC`, como no exemplo oficial `COMM/IP`), então dispensa uma porta COM virtual. Isso foi verificado com um cliente próprio, mas **ainda não com o aplicativo SystemView**.
- Timestamp do trace calculado pelo SysTick (ciclos de CPU a 170 MHz), e não pelo DWT, para valer igual na placa e no Renode (onde o DWT do `.repl` roda a 72 MHz).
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
| Trace SystemView: tarefas, ready/bloqueio, trocas de contexto, idle, ISR SysTick, API (yield/delay/wait/signal/tryWait) | Core/Inc/miros_trace.h, Core/Trace/*, ThirdParty/SEGGER | Implementado. Verificado no Renode com `tools/sysview_capture.py`; **não** verificado no aplicativo SystemView nem na placa |
| Transporte LPUART1 921 600 baud, protocolo REC, comandos estendidos | Core/Trace/sysview_uart.cpp | Verificado no Renode (handshake, START, GET_MODULE) |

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
  - As 7 tarefas aparecem pelo nome, e o módulo "MiROS" é descrito.
- **Regressão da Fase 1 com o trace compilado:** 14/14 (preemptivo) e 13/13 (cooperativo). Build com `MIROS_TRACE=OFF` sem warnings. Arquivos de `Core/Trace` compilam vazios no estilo CubeIDE.
- **Teste negativo:** a primeira versão da ISR de RX perdia o comando `GET_MODULE` (2 bytes) e o teste detectou. Corrigido com a retenção dos comandos estendidos.
- **Teste negativo (Fase 1):** sem o salvamento de s16–s31 no PendSV, o teste acusou 588 erros de FPU, o que comprova a sensibilidade. O código foi restaurado e retestado.
- **Antes da Fase 1:** a demo dos 3 contadores bateu exatamente com os períodos no Renode 1.17, e a depuração por GDB (breakpoint, variáveis) funcionou.
- **Não testado:** a placa física; o F5 de dentro do VS Code; o **aplicativo SEGGER SystemView** (não instalado).

## Dependências importantes
GNU Arm toolchain (MSYS2 ucrt64, GCC 16.1), CMake + Ninja, gdb-multiarch, Renode 1.17.0 portable, STM32G4 HAL/CMSIS (em `Drivers/`), SEGGER SystemView V4.12.0 + RTT V8.58.0 (em `ThirdParty/SEGGER/`), Python 3.12 (para o cliente de captura e o teste da Fase 2). Para visualizar o trace: aplicativo SEGGER SystemView, a ser instalado pelo usuário.

## Últimas alterações
- 25/11/2026: diagnóstico inicial; toolchain, CMake e VS Code; Renode 1.17; correção do clock.
- 25/11/2026: `git init` + commit inicial (`294c05f`).
- 25/11/2026: **Fase 1** commitada (`1e9dfdd`).
- 25/11/2026: **Fase 2** (ver CHANGELOG): trace SEGGER SystemView via LPUART1, cliente de captura e teste automatizado.

## Próximas tarefas recomendadas
1. Commit da Fase 2 (com autorização).
2. Instalar o SEGGER SystemView e conferir a linha do tempo ao vivo (recorder IP 127.0.0.1:19111).
3. Fase 3: produtor/consumidor (FIFO circular + 3 semáforos).
4. Fase 4: EDF + tarefas periódicas com ativação absoluta.
5. README técnico e declaração de uso de IA generativa.
