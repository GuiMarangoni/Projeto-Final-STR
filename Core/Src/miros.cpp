/****************************************************************************
* MInimal Real-time Operating System (MiROS), GNU-ARM port.
*
* This software is a teaching aid to illustrate the concepts underlying
* a Real-Time Operating System (RTOS). The main goal of the software is
* simplicity and clear presentation of the concepts, but without dealing
* with various corner cases, portability, or error handling. For these
* reasons, the software is generally NOT intended or recommended for use
* in commercial applications.
*
* Copyright (C) 2018 Miro Samek. All Rights Reserved.
*
* SPDX-License-Identifier: GPL-3.0-or-later
*
* This program is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program. If not, see <https://www.gnu.org/licenses/>.
*
* Git repo:
* https://github.com/QuantumLeaps/MiROS
****************************************************************************/
/*
 * Núcleo portátil do kernel (independe do hardware). O código específico
 * do Cortex-M4F está em miros_port_cm4f.cpp; o da placa, em bsp.cpp.
 *
 * Fase 1: TCB como classe, yield() cooperativo, semáforo com fila FIFO de
 *         bloqueio, estados explícitos e preempção por tick opcional.
 * Fase 4: base de tempo por software — fila de temporizadores ordenada por
 *         instante absoluto (ticks), processada pela rotina genérica de
 *         tick; escalonador EDF (ou RM) para threads de tempo real com
 *         round-robin entre as threads comuns; tarefas periódicas e
 *         contabilização do tempo de CPU por thread.
 */
#include <cstddef>
#include <cstdint>
#include "miros.h"
#include "miros_port.h"
#include "miros_trace.h"
#include "qassert.h"

Q_DEFINE_THIS_FILE

namespace rtos {

/* Thread atual e próxima: linkage C porque o PendSV (assembly) as acessa
 * pelos nomes "OS_curr" e "OS_next". */
extern "C" {
Thread * volatile OS_curr = nullptr;
Thread * volatile OS_next = nullptr;
}

namespace {
constexpr uint32_t STACK_FILL = 0xDEADBEEFU;
Thread idleThread;

/* Comparação de instantes em ticks tolerante ao "wrap" do contador de 32
 * bits: válida enquanto as diferenças forem menores que 2^31 ticks. */
inline bool timeBefore(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) < 0;
}
inline bool timeReached(uint32_t t, uint32_t now) {
    return static_cast<int32_t>(t - now) <= 0;
}
} // namespace

/* Estado interno do kernel. Todas as funções devem ser chamadas com as
 * interrupções desabilitadas (dentro de port::CriticalSection). */
class Kernel {
public:
    static void add(Thread *t, uint32_t entry, void *arg,
                    std::span<uint32_t> stack, char const *name);
    static void sched();
    static void tick();
    static void makeReady(Thread *t);
    static void makeNotReady(Thread *t, ThreadState newState);
    static void wake(Thread *t);            /* makeReady + preempção se cabível */
    static void sleepUntil(Thread *t, uint32_t tick);

    /* fila de temporizadores */
    static void timerInsert(TimerNode *n);
    static void timerRemove(TimerNode *n);

    static void setRealTime(Thread *t, uint32_t period, uint32_t deadline) {
        t->period_ = period;
        t->deadline_ = deadline;
        rtMask_ |= bit(t);
    }
    static void setDeadline(Thread *t, uint32_t deadline) {
        t->deadline_ = deadline;
    }

    static uint64_t nowCycles();
    static void accountSwitch();            /* no PendSV: tempo de CPU */
    static uint64_t cpuCycles(Thread const *t);

    static Thread *idle() { return &idleThread; }
    static uint32_t ticks() { return tickCtr_; }
    static uint32_t threadCount() { return threadNum_; }
    static Thread const *threadAt(uint32_t i) {
        return (i < threadNum_) ? threads_[i] : nullptr;
    }

private:
    static uint32_t bit(Thread const *t) { return 1U << (t->id_ - 1U); }

    /* 'a' é mais urgente que 'b' (ambas de tempo real)? */
    static bool moreUrgent(Thread const *a, Thread const *b) {
        if constexpr (SCHED_EDF) {
            return timeBefore(a->deadline_, b->deadline_);   /* EDF */
        } else {
            return a->period_ < b->period_;                  /* RM */
        }
    }
    static Thread *pickRealTime();
    static Thread *pickRoundRobin();
    static void threadTimerFired(TimerNode *n);

public:
    static void softTimerFired(TimerNode *n);

private:

    static Thread *threads_[MAX_THREADS + 1U];  /* [0] = idle */
    static uint32_t readySet_;                  /* bit (id-1) = pronta */
    static uint32_t rtMask_;                    /* bit (id-1) = tempo real */
    static uint8_t threadNum_;                  /* threads registradas */
    static uint8_t lastIdx_;                    /* última escolhida (RR) */
    static volatile uint32_t tickCtr_;
    static TimerNode *timerHead_;               /* fila ordenada por expiry */
    static uint64_t lastSwitchCycles_;
};

Thread *Kernel::threads_[MAX_THREADS + 1U];
uint32_t Kernel::readySet_;
uint32_t Kernel::rtMask_;
uint8_t Kernel::threadNum_;
uint8_t Kernel::lastIdx_;
volatile uint32_t Kernel::tickCtr_;
TimerNode *Kernel::timerHead_;
uint64_t Kernel::lastSwitchCycles_;

void Kernel::add(Thread *t, uint32_t entry, void *arg,
                 std::span<uint32_t> stack, char const *name) {
    static_assert(offsetof(Thread, sp_) == 0U,
                  "PendSV_Handler exige sp_ no offset 0 do TCB");
    Q_REQUIRE(threadNum_ < Q_DIM(threads_));

    /* pré-preenche a pilha para medir a marca d'água de uso */
    for (uint32_t &w : stack) {
        w = STACK_FILL;
    }
    t->stack_ = stack;
    t->sp_ = port::initStackFrame(stack.data() + stack.size(), entry, arg);
    t->id_ = threadNum_;
    t->nextWaiter_ = nullptr;
    t->name_ = (name != nullptr) ? name : "";
    t->sleepTimer_.fire = &threadTimerFired;
    t->sleepTimer_.owner = t;
    t->sleepTimer_.linked = false;
    threads_[threadNum_] = t;
    ++threadNum_;
    trace::threadCreate(t);

    if (t == &idleThread) {
        t->state_ = ThreadState::Ready;   /* a idle nunca entra no readySet */
    } else {
        makeReady(t);
    }
}

void Kernel::makeReady(Thread *t) {
    t->state_ = ThreadState::Ready;
    if (t != &idleThread) {
        readySet_ |= bit(t);
        trace::threadReady(t);
    }
}

void Kernel::makeNotReady(Thread *t, ThreadState newState) {
    Q_REQUIRE(t != &idleThread);
    t->state_ = newState;
    readySet_ &= ~bit(t);
    trace::threadNotReady(t, newState);
}

/* Uma thread ficou pronta por um evento (semáforo, temporizador). Decide
 * se a CPU deve ser realocada imediatamente:
 *  - a CPU está (ou estava indo) para a idle; ou
 *  - a thread é de tempo real e é mais urgente que a escolhida atual
 *    (preempção EDF/RM, sempre ativa para tempo real).
 * Entre threads comuns (round-robin) não há preempção por evento. */
void Kernel::wake(Thread *t) {
    makeReady(t);
    Thread const *next = OS_next;
    if (next == nullptr) {
        return;                     /* OS_run() ainda não escalonou */
    }
    if (next == &idleThread) {
        sched();
    } else if (t->isRealTime()
               && (!next->isRealTime() || moreUrgent(t, next))) {
        sched();
    }
}

/* Tempo real pronto mais urgente (EDF: menor deadline; RM: menor período).
 * Empate: mantém a thread atual (evita troca inútil); senão, menor id. */
Thread *Kernel::pickRealTime() {
    uint32_t candidates = readySet_ & rtMask_;
    Thread *best = nullptr;
    while (candidates != 0U) {
        uint32_t const i = static_cast<uint32_t>(__builtin_ctz(candidates));
        candidates &= candidates - 1U;
        Thread *t = threads_[i + 1U];
        if ((best == nullptr) || moreUrgent(t, best)
            || (!moreUrgent(best, t) && (t == OS_curr))) {
            best = t;
        }
    }
    return best;
}

/* Round-robin entre as threads comuns prontas. */
Thread *Kernel::pickRoundRobin() {
    uint32_t const candidates = readySet_ & ~rtMask_;
    if (candidates == 0U) {
        return nullptr;
    }
    uint8_t idx = lastIdx_;
    do {
        ++idx;
        if (idx >= threadNum_) {
            idx = 1U;
        }
    } while ((candidates & (1U << (idx - 1U))) == 0U);
    lastIdx_ = idx;
    return threads_[idx];
}

/* Escolhe a próxima thread — tempo real (EDF/RM) tem precedência sobre as
 * comuns (round-robin); idle se nenhuma — e, se for diferente da atual,
 * solicita a troca de contexto. */
void Kernel::sched() {
    Thread *next = pickRealTime();
    if (next == nullptr) {
        next = pickRoundRobin();
    }
    if (next == nullptr) {
        next = &idleThread;
    }

    /* atualiza estados: uma escolha anterior ainda não efetivada pelo
     * PendSV, ou a thread atual, voltam a "Ready" se ainda estavam rodando */
    Thread *pending = OS_next;
    if ((pending != nullptr) && (pending != next)
        && (pending->state_ == ThreadState::Running)) {
        pending->state_ = ThreadState::Ready;
    }
    Thread *curr = OS_curr;
    if ((curr != nullptr) && (curr != next)
        && (curr->state_ == ThreadState::Running)) {
        curr->state_ = ThreadState::Ready;
    }
    next->state_ = ThreadState::Running;
    OS_next = next;

    if (next != curr) {
        port::requestContextSwitch();
    }
}

/* ---------------- fila de temporizadores (tempo por software) ---------------- */
/* Insere em ordem crescente de expiry (O(n), chamada fora do tick ou no
 * rearmamento de temporizadores periódicos). */
void Kernel::timerInsert(TimerNode *n) {
    Q_REQUIRE(!n->linked);
    TimerNode **pp = &timerHead_;
    while ((*pp != nullptr) && !timeBefore(n->expiry, (*pp)->expiry)) {
        pp = &(*pp)->next;
    }
    n->next = *pp;
    *pp = n;
    n->linked = true;
}

void Kernel::timerRemove(TimerNode *n) {
    if (!n->linked) {
        return;
    }
    TimerNode **pp = &timerHead_;
    while ((*pp != nullptr) && (*pp != n)) {
        pp = &(*pp)->next;
    }
    if (*pp == n) {
        *pp = n->next;
    }
    n->next = nullptr;
    n->linked = false;
}

void Kernel::threadTimerFired(TimerNode *n) {
    Thread *t = static_cast<Thread *>(n->owner);
    if (t->state_ == ThreadState::Delayed) {
        wake(t);
    }
}

/* Um tick: avança o tempo global e dispara os temporizadores vencidos.
 * Custo proporcional ao nº de temporizadores que vencem neste tick. */
void Kernel::tick() {
    tickCtr_ = tickCtr_ + 1U;
    uint32_t const now = tickCtr_;
    while ((timerHead_ != nullptr) && timeReached(timerHead_->expiry, now)) {
        TimerNode *n = timerHead_;
        timerHead_ = n->next;
        n->next = nullptr;
        n->linked = false;
        n->fire(n);
    }
}

void Kernel::sleepUntil(Thread *t, uint32_t tick) {
    t->sleepTimer_.expiry = tick;
    timerInsert(&t->sleepTimer_);
    makeNotReady(t, ThreadState::Delayed);
}

/* ---------------- tempo de CPU ---------------- */
uint64_t Kernel::nowCycles() {
    uint32_t ticks = tickCtr_;
    uint32_t sub = port::subTickCycles();
    if (port::tickPending()) {          /* o tick virou mas a ISR não rodou */
        sub = port::subTickCycles();
        ++ticks;
    }
    return static_cast<uint64_t>(ticks) * port::cyclesPerTick() + sub;
}

void Kernel::accountSwitch() {
    uint64_t const now = nowCycles();
    Thread *curr = OS_curr;
    if (curr != nullptr) {
        curr->cpuCycles_ += now - lastSwitchCycles_;
    }
    lastSwitchCycles_ = now;
}

uint64_t Kernel::cpuCycles(Thread const *t) {
    uint64_t c = t->cpuCycles_;
    if (t == OS_curr) {
        c += nowCycles() - lastSwitchCycles_;
    }
    return c;
}

/* Chamada pelo PendSV_Handler (assembly) imediatamente antes de restaurar
 * o contexto de OS_next, com interrupções desabilitadas. */
extern "C" void miros_onContextSwitch(void) {
    Kernel::accountSwitch();
    trace::contextSwitch(OS_next, OS_next == &idleThread);
}

/* ======================= Thread ======================= */
void Thread::start(ThreadHandler handler, std::span<uint32_t> stack,
                   char const *name) {
    Q_REQUIRE(handler != nullptr);
    Q_REQUIRE(stack.size() >= MIN_STACK_WORDS);
    Q_REQUIRE(state_ == ThreadState::Dormant);

    port::CriticalSection cs;
    Kernel::add(this, reinterpret_cast<uint32_t>(handler), nullptr, stack, name);
}

void Thread::start(ThreadHandlerArg handler, void *arg,
                   std::span<uint32_t> stack, char const *name) {
    Q_REQUIRE(handler != nullptr);
    Q_REQUIRE(stack.size() >= MIN_STACK_WORDS);
    Q_REQUIRE(state_ == ThreadState::Dormant);

    port::CriticalSection cs;
    Kernel::add(this, reinterpret_cast<uint32_t>(handler), arg, stack, name);
}

uint64_t Thread::cpuCycles() const {
    port::CriticalSection cs;
    return Kernel::cpuCycles(this);
}

uint32_t Thread::stackFreeWords() const {
    uint32_t n = 0U;
    for (uint32_t w : stack_) {
        if (w != STACK_FILL) {
            break;
        }
        ++n;
    }
    return n;
}

/* ===================== Semaphore ====================== */
void Semaphore::enqueue(Thread *t) {
    t->nextWaiter_ = nullptr;
    if (tail_ == nullptr) {
        head_ = t;
    } else {
        tail_->nextWaiter_ = t;
    }
    tail_ = t;
}

Thread *Semaphore::dequeue() {
    Thread *t = head_;
    if (t != nullptr) {
        head_ = t->nextWaiter_;
        if (head_ == nullptr) {
            tail_ = nullptr;
        }
        t->nextWaiter_ = nullptr;
    }
    return t;
}

void Semaphore::wait() {
    Q_REQUIRE(!port::inIsr());
    Q_REQUIRE(port::irqEnabled());
    trace::apiCall(trace::Api::SemWait, reinterpret_cast<uint32_t>(this));

    {
        port::CriticalSection cs;
        Thread *curr = OS_curr;
        Q_REQUIRE(curr != Kernel::idle());

        if (count_ > 0U) {
            count_ = count_ - 1U;
        } else {
            /* sem crédito: bloqueia (sai do readySet) e entra na fila FIFO.
             * Quem fizer signal() transfere o crédito diretamente a esta
             * thread, que retoma a execução após o fim da seção crítica. */
            enqueue(curr);
            Kernel::makeNotReady(curr, ThreadState::Blocked);
            Kernel::sched();
        }
    }
    trace::apiReturn(trace::Api::SemWait, 0U);
}

bool Semaphore::tryWait() {
    bool ok = false;
    {
        port::CriticalSection cs;
        if (count_ > 0U) {
            count_ = count_ - 1U;
            ok = true;
        }
    }
    trace::apiCall(trace::Api::SemTryWait, reinterpret_cast<uint32_t>(this));
    trace::apiReturn(trace::Api::SemTryWait, ok ? 1U : 0U);
    return ok;
}

void Semaphore::signal() {
    trace::apiCall(trace::Api::SemSignal, reinterpret_cast<uint32_t>(this));
    port::CriticalSection cs;
    Thread *t = dequeue();
    if (t != nullptr) {
        Kernel::wake(t);
    } else if (count_ < max_) {
        count_ = count_ + 1U;
    }
}

/* ===================== SoftTimer ====================== */
void SoftTimer::start(uint32_t delayTicks, uint32_t periodTicks,
                      Callback cb, void *arg) {
    Q_REQUIRE(delayTicks > 0U);
    Q_REQUIRE(cb != nullptr);
    port::CriticalSection cs;
    Kernel::timerRemove(&node_);
    cb_ = cb;
    arg_ = arg;
    period_ = periodTicks;
    node_.fire = &Kernel::softTimerFired;
    node_.owner = this;
    node_.expiry = Kernel::ticks() + delayTicks;
    Kernel::timerInsert(&node_);
}

void SoftTimer::stop() {
    port::CriticalSection cs;
    Kernel::timerRemove(&node_);
}

/* Na ISR do tick: executa o callback e, se periódico, rearma no próximo
 * instante absoluto (expiry += período, sem acumular atraso). */
void Kernel::softTimerFired(TimerNode *n) {
    auto *tm = static_cast<SoftTimer *>(n->owner);
    tm->cb_(tm->arg_);
    if ((tm->period_ > 0U) && !n->linked) {
        n->expiry += tm->period_;
        timerInsert(n);
    }
}

/* =================== PeriodicTask ===================== */
void PeriodicTask::start(Job job, void *ctx, Config cfg,
                         std::span<uint32_t> stack, char const *name) {
    Q_REQUIRE(job != nullptr);
    Q_REQUIRE(cfg.periodTicks > 0U);
    if (cfg.deadlineTicks == 0U) {
        cfg.deadlineTicks = cfg.periodTicks;
    }
    Q_REQUIRE(cfg.deadlineTicks <= cfg.periodTicks);
    job_ = job;
    ctx_ = ctx;
    cfg_ = cfg;
    thread_.start(&PeriodicTask::entry, this, stack, name);
    {
        port::CriticalSection cs;
        Kernel::setRealTime(&thread_, cfg.periodTicks,
                            cfg.offsetTicks + cfg.deadlineTicks);
    }
}

void PeriodicTask::entry(void *self) {
    static_cast<PeriodicTask *>(self)->loop();
}

void PeriodicTask::loop() {
    uint32_t const cyclesPerUs = OS_cyclesPerTick() / (1000000U / TICKS_PER_SEC);
    uint32_t release = cfg_.offsetTicks;
    for (;;) {
        uint32_t const deadline = release + cfg_.deadlineTicks;
        {
            /* espera a próxima ativação; o deadline absoluto é definido
             * ANTES de a thread voltar a ficar pronta (ordem EDF correta) */
            port::CriticalSection cs;
            Kernel::setDeadline(&thread_, deadline);
            if (!timeReached(release, Kernel::ticks())) {
                Kernel::sleepUntil(&thread_, release);
            }
            Kernel::sched();
        }

        trace::apiCall(trace::Api::JobStart, stats_.jobs);
        job_(ctx_);

        /* tempo de resposta = fim do job - instante de ativação */
        uint64_t const releaseCycles =
            static_cast<uint64_t>(release) * OS_cyclesPerTick();
        uint64_t const now = OS_getCycles();
        uint32_t const respUs =
            static_cast<uint32_t>((now - releaseCycles) / cyclesPerUs);
        uint32_t const deadlineUs = cfg_.deadlineTicks * (1000000U / TICKS_PER_SEC);
        stats_.lastResponseUs = respUs;
        if (respUs > stats_.maxResponseUs) {
            stats_.maxResponseUs = respUs;
        }
        if (respUs > deadlineUs) {
            stats_.misses = stats_.misses + 1U;
            uint32_t const late = respUs - deadlineUs;
            if (late > stats_.maxLatenessUs) {
                stats_.maxLatenessUs = late;
            }
            trace::apiCall(trace::Api::DeadlineMiss, late);
        }
        stats_.jobs = stats_.jobs + 1U;
        trace::apiReturn(trace::Api::JobStart, respUs);

        release += cfg_.periodTicks;    /* ativação absoluta: sem deriva */
    }
}

/* ===================== API do kernel ===================== */
void OS_init(std::span<uint32_t> idleStack) {
    trace::init();
    idleThread.start([] {
        for (;;) {
            OS_onIdle();
        }
    }, idleStack, "idle");
}

void OS_run() {
    port::init();
    OS_onStartup();   /* clock e temporizador do tick (BSP) */

    {
        port::CriticalSection cs;
        Kernel::sched();
    }   /* ao reabilitar as interrupções o PendSV entra na 1ª thread */

    Q_ERROR();        /* nunca deve chegar aqui */
    for (;;) {
    }
}

void OS_yield() {
    Q_REQUIRE(!port::inIsr());
    Q_REQUIRE(port::irqEnabled());
    trace::apiCall(trace::Api::Yield, 0U);
    {
        port::CriticalSection cs;
        Kernel::sched();  /* round-robin: passa a vez à próxima pronta */
    }
    trace::apiReturn(trace::Api::Yield, 0U);
}

void OS_sleepUntil(uint32_t tick) {
    Q_REQUIRE(!port::inIsr());
    Q_REQUIRE(port::irqEnabled());
    port::CriticalSection cs;
    Thread *curr = OS_curr;
    Q_REQUIRE(curr != Kernel::idle());
    if (!timeReached(tick, Kernel::ticks())) {
        Kernel::sleepUntil(curr, tick);
        Kernel::sched();
    }
}

void OS_delay(uint32_t ticks) {
    Q_REQUIRE(ticks > 0U);          /* 0 bloquearia a thread para sempre */
    Q_REQUIRE(!port::inIsr());
    Q_REQUIRE(port::irqEnabled());
    trace::apiCall(trace::Api::Delay, ticks);
    {
        port::CriticalSection cs;
        Thread *curr = OS_curr;
        Q_REQUIRE(curr != Kernel::idle());
        Kernel::sleepUntil(curr, Kernel::ticks() + ticks);
        Kernel::sched();
    }
    trace::apiReturn(trace::Api::Delay, 0U);
}

Thread const *OS_currentThread() {
    return OS_curr;
}

uint32_t OS_getTicks() {
    return Kernel::ticks();
}

uint64_t OS_getCycles() {
    port::CriticalSection cs;
    return Kernel::nowCycles();
}

uint32_t OS_cyclesPerTick() {
    return port::cyclesPerTick();
}

uint32_t OS_threadCount() {
    return Kernel::threadCount();
}

Thread const *OS_threadAt(uint32_t i) {
    return Kernel::threadAt(i);
}

void OS_tickIsr() {
    port::CriticalSection cs;
    Kernel::tick();                 /* temporizadores vencidos -> wake() */
    if constexpr (PREEMPTIVE) {
        if (OS_curr != nullptr) {
            Kernel::sched();        /* time-slicing entre threads comuns */
        }
    }
}

} // namespace rtos
