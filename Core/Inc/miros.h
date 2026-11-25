/*
 * miros.h — API do kernel MiROS estendido (C++20)
 *
 *  Created on: Feb 6, 2025
 *      Author: guilh
 *
 * Fase 1: TCB como classe (rtos::Thread), yield() cooperativo e semáforo
 * com fila de bloqueio FIFO (rtos::Semaphore). Sem alocação dinâmica:
 * threads, pilhas e semáforos são objetos estáticos da aplicação.
 */

#ifndef INC_MIROS_H_
#define INC_MIROS_H_

#include <cstdint>
#include <span>

/* Preempção por tick (time-slicing round-robin entre threads prontas).
 * 1 = preemptivo (padrão); 0 = puramente cooperativo: a troca de contexto
 * só ocorre em OS_yield(), OS_delay() e Semaphore::wait(). */
#ifndef MIROS_PREEMPTIVE
#define MIROS_PREEMPTIVE 1
#endif

namespace rtos {

inline constexpr uint32_t TICKS_PER_SEC = 100U;
inline constexpr uint32_t MAX_THREADS   = 32U;   /* sem contar a idle */
inline constexpr bool     PREEMPTIVE    = (MIROS_PREEMPTIVE != 0);

/* Estados de uma thread. "Running" é a thread que detém a CPU (OS_curr). */
enum class ThreadState : uint8_t {
    Dormant,    /* ainda não iniciada */
    Ready,      /* pronta, aguardando CPU */
    Running,    /* executando */
    Delayed,    /* bloqueada em OS_delay() até o timeout expirar */
    Blocked     /* bloqueada em um semáforo (espera passiva) */
};

using ThreadHandler = void (*)();

class Semaphore;
class Kernel;   /* detalhes internos do kernel (definida em miros.cpp) */

/* Thread Control Block (TCB).
 * ATENÇÃO: sp_ DEVE ser o primeiro membro — o PendSV_Handler (assembly)
 * lê/escreve o stack pointer salvo no deslocamento 0 do objeto. */
class Thread {
public:
    constexpr Thread() = default;
    Thread(Thread const &) = delete;
    Thread &operator=(Thread const &) = delete;

    /* Prepara o frame inicial na pilha e registra a thread como pronta.
     * 'name' aparece no trace (SystemView). */
    void start(ThreadHandler handler, std::span<uint32_t> stack,
               char const *name = "thread");

    ThreadState state() const { return state_; }
    uint8_t     id() const    { return id_; }
    char const *name() const  { return name_; }
    std::span<uint32_t const> stack() const { return stack_; }

    /* Palavras da pilha nunca usadas (marca d'água do padrão 0xDEADBEEF). */
    uint32_t stackFreeWords() const;

private:
    friend class Kernel;
    friend class Semaphore;

    void *sp_ = nullptr;                 /* stack pointer salvo (offset 0!) */
    uint32_t timeout_ = 0U;              /* contador de OS_delay() */
    std::span<uint32_t> stack_{};        /* região de pilha da thread */
    Thread *nextWaiter_ = nullptr;       /* encadeamento na fila do semáforo */
    char const *name_ = "";
    ThreadState state_ = ThreadState::Dormant;
    uint8_t id_ = 0U;                    /* índice na tabela do kernel (0 = idle) */
};

/* Semáforo contador com fila de bloqueio FIFO (lista ligada intrusiva
 * pelos próprios TCBs: nenhuma memória extra, nenhuma alocação). */
class Semaphore {
public:
    constexpr explicit Semaphore(uint32_t initial, uint32_t max = UINT32_MAX)
        : count_(initial), max_(max) {}
    Semaphore(Semaphore const &) = delete;
    Semaphore &operator=(Semaphore const &) = delete;

    /* P(): consome um crédito; sem crédito, bloqueia a thread (passivo).
     * Não pode ser chamada de ISR nem da idle thread. */
    void wait();

    /* Tenta consumir um crédito sem bloquear. Pode ser chamada de ISR. */
    bool tryWait();

    /* V(): acorda a primeira thread da fila ou devolve um crédito.
     * Pode ser chamada de threads ou de ISRs. */
    void signal();

    uint32_t count() const { return count_; }
    bool hasWaiters() const { return head_ != nullptr; }

private:
    void enqueue(Thread *t);
    Thread *dequeue();

    volatile uint32_t count_;
    uint32_t const max_;
    Thread *head_ = nullptr;
    Thread *tail_ = nullptr;
};

/* Tamanho mínimo de pilha aceito por Thread::start (palavras de 32 bits):
 * frame inicial (17) + frame estendido de FPU (18) + s16-s31 (16) + folga. */
inline constexpr uint32_t MIN_STACK_WORDS = 96U;

/* ---- API do kernel ---- */
void OS_init(std::span<uint32_t> idleStack);
[[noreturn]] void OS_run();           /* transfere o controle ao kernel */
void OS_yield();                      /* cede a CPU voluntariamente */
void OS_delay(uint32_t ticks);        /* bloqueia por 'ticks' (> 0) */
Thread const *OS_currentThread();
uint32_t OS_getTicks();               /* ticks desde OS_run() */
uint32_t OS_threadCount();            /* threads registradas (inclui a idle) */
Thread const *OS_threadAt(uint32_t i);/* i = 0 é a idle */

/* Rotina genérica do tick do sistema: deve ser chamada pela ISR do
 * temporizador da plataforma (no STM32: SysTick_Handler). */
void OS_tickIsr();

/* Callbacks da plataforma (BSP) */
void OS_onStartup();                  /* configura clock e tick */
void OS_onIdle();                     /* chamada continuamente pela idle */

} // namespace rtos

#endif /* INC_MIROS_H_ */
