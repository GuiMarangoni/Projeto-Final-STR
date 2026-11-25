/*
 * miros.h — API do kernel MiROS estendido (C++20)
 *
 *  Created on: Feb 6, 2025
 *      Author: guilh
 *
 * Fase 1: TCB como classe (rtos::Thread), yield() cooperativo e semáforo
 * com fila de bloqueio FIFO (rtos::Semaphore).
 * Fase 4: base de tempo por software (fila de temporizadores sobre o tick
 * global), escalonador EDF (ou RM) para threads de tempo real, tarefas
 * periódicas run-to-completion (rtos::PeriodicTask) e temporizadores de
 * software (rtos::SoftTimer).
 * Sem alocação dinâmica: tudo é objeto estático da aplicação.
 */

#ifndef INC_MIROS_H_
#define INC_MIROS_H_

#include <cstdint>
#include <span>

/* Preempção por tick (time-slicing round-robin entre threads comuns).
 * 1 = preemptivo (padrão); 0 = cooperativo entre threads comuns: a troca
 * só ocorre em OS_yield(), OS_delay() e Semaphore::wait(). Threads de tempo
 * real (PeriodicTask) SEMPRE preemptam threads comuns e as de deadline maior. */
#ifndef MIROS_PREEMPTIVE
#define MIROS_PREEMPTIVE 1
#endif

/* Política para threads de tempo real: 1 = EDF (deadline absoluto mais
 * próximo, dinâmica; padrão), 0 = RM (Rate Monotonic: menor período,
 * prioridade fixa — usado para comparação). */
#ifndef MIROS_SCHED_EDF
#define MIROS_SCHED_EDF 1
#endif

namespace rtos {

inline constexpr uint32_t TICKS_PER_SEC = 100U;
inline constexpr uint32_t MAX_THREADS   = 32U;   /* sem contar a idle */
inline constexpr bool     PREEMPTIVE    = (MIROS_PREEMPTIVE != 0);
inline constexpr bool     SCHED_EDF     = (MIROS_SCHED_EDF != 0);

/* Estados de uma thread. "Running" é a thread que detém a CPU (OS_curr). */
enum class ThreadState : uint8_t {
    Dormant,    /* ainda não iniciada */
    Ready,      /* pronta, aguardando CPU */
    Running,    /* executando */
    Delayed,    /* dormindo até um instante (OS_delay/OS_sleepUntil/ativação) */
    Blocked     /* bloqueada em um semáforo (espera passiva) */
};

using ThreadHandler    = void (*)();
using ThreadHandlerArg = void (*)(void *arg);

class Semaphore;
class Mutex;
class Kernel;   /* detalhes internos do kernel (definida em miros.cpp) */
class Thread;
class SoftTimer;

/* Nó da fila de temporizadores do kernel (ordenada por 'expiry', em ticks
 * absolutos). Embutido em Thread (despertar) e em SoftTimer. */
struct TimerNode {
    uint32_t expiry = 0U;
    TimerNode *next = nullptr;
    void (*fire)(TimerNode *node) = nullptr;   /* chamada na ISR do tick */
    void *owner = nullptr;
    bool linked = false;
};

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
    /* Variante com argumento (entregue como 1º parâmetro do handler). */
    void start(ThreadHandlerArg handler, void *arg, std::span<uint32_t> stack,
               char const *name = "thread");

    ThreadState state() const { return state_; }
    uint8_t     id() const    { return id_; }
    char const *name() const  { return name_; }
    std::span<uint32_t const> stack() const { return stack_; }

    /* Tempo real: período (0 = thread comum, sem deadline) e deadline
     * absoluto da ativação corrente (em ticks) — parâmetros BASE. */
    bool     isRealTime() const { return period_ != 0U; }
    uint32_t period() const     { return period_; }
    uint32_t deadline() const   { return deadline_; }

    /* Urgência EFETIVA usada pelo escalonador: igual à base, ou herdada
     * de um esperador mais urgente de um Mutex que esta thread detém (PIP). */
    bool     effectiveRealTime() const { return effRt_; }
    uint32_t effectiveDeadline() const { return effDeadline_; }
    uint32_t effectivePeriod() const   { return effPeriod_; }
    bool     isInheriting() const { return inheriting_; }

    /* Tempo de CPU consumido pela thread, em ciclos (inclui a fatia atual). */
    uint64_t cpuCycles() const;

    /* Palavras da pilha nunca usadas (marca d'água do padrão 0xDEADBEEF). */
    uint32_t stackFreeWords() const;

private:
    friend class Kernel;
    friend class Semaphore;
    friend class Mutex;

    void *sp_ = nullptr;                 /* stack pointer salvo (offset 0!) */
    std::span<uint32_t> stack_{};        /* região de pilha da thread */
    Thread *nextWaiter_ = nullptr;       /* encadeamento na fila de espera */
    Mutex *heldMutexes_ = nullptr;       /* mutexes detidos (lista) */
    Mutex *blockedOn_ = nullptr;         /* mutex que esta thread espera */
    char const *name_ = "";
    TimerNode sleepTimer_{};             /* despertar (OS_delay/ativação) */
    uint64_t cpuCycles_ = 0U;            /* tempo de CPU acumulado */
    uint32_t period_ = 0U;               /* > 0: thread de tempo real */
    uint32_t deadline_ = 0U;             /* deadline absoluto (ticks) */
    uint32_t effPeriod_ = 0U;            /* urgência efetiva (com herança) */
    uint32_t effDeadline_ = 0U;
    bool effRt_ = false;
    bool inheriting_ = false;            /* urgência efetiva veio de um esperador */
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

/* Mutex com Protocolo de Herança de Prioridade (PIP) — Fase 5.
 * Com EDF, a "prioridade" é o deadline: enquanto houver esperadores, o
 * dono herda a urgência efetiva do esperador mais urgente (herança de
 * deadline; com RM, de período). A herança é transitiva (se o dono também
 * espera outro mutex, propaga-se pela cadeia) e é desfeita no unlock(),
 * considerando os mutexes que o dono ainda detém. A fila de espera é
 * ordenada por urgência efetiva (FIFO entre iguais).
 * Não recursivo; só pode ser usado por threads (não em ISR); unlock() só
 * pelo dono. */
class Mutex {
public:
    constexpr Mutex() = default;
    Mutex(Mutex const &) = delete;
    Mutex &operator=(Mutex const &) = delete;

    void lock();
    bool tryLock();
    void unlock();

    Thread const *owner() const { return owner_; }
    bool hasWaiters() const { return head_ != nullptr; }

private:
    friend class Kernel;
    Thread *owner_ = nullptr;
    Thread *head_ = nullptr;             /* esperadores, mais urgente primeiro */
    Mutex *nextHeld_ = nullptr;          /* lista de mutexes do mesmo dono */
};

/* Temporizador de software (fila de temporizadores do kernel). O callback
 * executa no contexto da ISR do tick: deve ser curto e não bloquear (pode,
 * por exemplo, chamar Semaphore::signal()). */
class SoftTimer {
public:
    using Callback = void (*)(void *arg);

    constexpr SoftTimer() = default;
    SoftTimer(SoftTimer const &) = delete;
    SoftTimer &operator=(SoftTimer const &) = delete;

    /* Dispara após 'delayTicks' (> 0) e, se 'periodTicks' > 0, a cada
     * 'periodTicks' depois disso (sem deriva: instantes absolutos). */
    void start(uint32_t delayTicks, uint32_t periodTicks, Callback cb, void *arg);
    void stop();
    bool active() const { return node_.linked; }

private:
    friend class Kernel;
    TimerNode node_{};
    uint32_t period_ = 0U;
    Callback cb_ = nullptr;
    void *arg_ = nullptr;
};

/* Tarefa periódica "run-to-completion": a cada período a função 'job' é
 * executada até o fim. Ativações em instantes absolutos
 * (release_k = offset + k * período), deadline relativo D <= período.
 * Com MIROS_SCHED_EDF a thread é escalonada pelo deadline absoluto
 * (release_k + D); senão, por prioridade fixa RM (menor período). */
class PeriodicTask {
public:
    using Job = void (*)(void *ctx);

    struct Config {
        uint32_t periodTicks;          /* T  (> 0) */
        uint32_t deadlineTicks = 0U;   /* D  (0 = igual ao período) */
        uint32_t offsetTicks = 0U;     /* fase da 1ª ativação */
    };

    struct Stats {
        uint32_t jobs;                 /* ativações concluídas */
        uint32_t misses;               /* jobs que terminaram após o deadline */
        uint32_t lastResponseUs;       /* release -> fim do job */
        uint32_t maxResponseUs;
        uint32_t maxLatenessUs;        /* maior atraso além do deadline */
    };

    constexpr PeriodicTask() = default;
    PeriodicTask(PeriodicTask const &) = delete;
    PeriodicTask &operator=(PeriodicTask const &) = delete;

    void start(Job job, void *ctx, Config cfg, std::span<uint32_t> stack,
               char const *name);

    Stats const &stats() const { return stats_; }
    Thread const &thread() const { return thread_; }
    Config const &config() const { return cfg_; }

private:
    static void entry(void *self);
    [[noreturn]] void loop();

    Thread thread_;
    Job job_ = nullptr;
    void *ctx_ = nullptr;
    Config cfg_{1U, 0U, 0U};
    Stats stats_{0U, 0U, 0U, 0U, 0U};
};

/* Tamanho mínimo de pilha aceito por Thread::start (palavras de 32 bits):
 * frame inicial (17) + frame estendido de FPU (18) + s16-s31 (16) + folga. */
inline constexpr uint32_t MIN_STACK_WORDS = 96U;

/* ---- API do kernel ---- */
void OS_init(std::span<uint32_t> idleStack);
[[noreturn]] void OS_run();           /* transfere o controle ao kernel */
void OS_yield();                      /* cede a CPU voluntariamente */
void OS_delay(uint32_t ticks);        /* bloqueia por 'ticks' (> 0) */
void OS_sleepUntil(uint32_t tick);    /* bloqueia até o tick absoluto */
Thread const *OS_currentThread();
uint32_t OS_getTicks();               /* ticks desde OS_run() */
uint64_t OS_getCycles();              /* tempo em ciclos de CPU (sub-tick) */
uint32_t OS_cyclesPerTick();
uint32_t OS_threadCount();            /* threads registradas (inclui a idle) */
Thread const *OS_threadAt(uint32_t i);/* i = 0 é a idle */

/* Rotina genérica do tick do sistema: deve ser chamada pela ISR do
 * temporizador da plataforma (no STM32: SysTick_Handler). É o ÚNICO ponto
 * de contato entre o hardware de tempo e o kernel. */
void OS_tickIsr();

/* Callbacks da plataforma (BSP) */
void OS_onStartup();                  /* configura clock e tick */
void OS_onIdle();                     /* chamada continuamente pela idle */

} // namespace rtos

#endif /* INC_MIROS_H_ */
