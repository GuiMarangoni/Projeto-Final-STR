/*
 * app_phase6.cpp — teste de herança de prioridade TRANSITIVA e de mutexes
 * aninhados (PIP em cadeia) — compilada com MIROS_APP=6
 *
 * Dois mutexes (A, B) e uma cadeia de bloqueio H -> M -> L, repetida a
 * cada período (1 s; EDF; tick 10 ms):
 *   L : D = 1000 ms, fase  0 ms — trava A; 60 ms de seção crítica
 *   M : D =  500 ms, fase 10 ms — trava B e depois A (bloqueia em L,
 *                                  segurando B)
 *   H : D =  100 ms, fase 20 ms — trava B (bloqueia em M)
 *   X : D =  200 ms, fase 30 ms — interferente: 100 ms de CPU, sem recurso
 *
 * Esperado com PIP transitivo:
 *   - L herda o deadline de H (via M) enquanto H espera  -> X não preempta L
 *   - ao soltar A, L volta à urgência base
 *   - ao soltar A, M CONTINUA herdando de H (ainda detém B com H esperando)
 *   - ao soltar B, M volta à urgência base
 *   - H cumpre o deadline; X nunca começa com H bloqueada
 * Sem transitividade, L herdaria só o deadline de M (mais folgado que o de
 * X): X preemptaria L e H perderia o deadline.
 */
#include "app.h"

#if MIROS_APP == 6

#include <array>
#include <cstdint>
#include "miros.h"
#include "miros_trace.h"

/* ------------------------- resultados do teste ------------------------- */
volatile uint32_t periods = 0U;                /* períodos completados por H */
volatile uint32_t lSawMDeadline = 0U;          /* L herdou o deadline de M */
volatile uint32_t lSawHDeadline = 0U;          /* L herdou o deadline de H (transitivo) */
volatile uint32_t lRestoredAfterUnlockA = 0U;  /* L voltou à base após soltar A */
volatile uint32_t mStillInheritsAfterA = 0U;   /* M herda de H após soltar A (aninhado) */
volatile uint32_t mRestoredAfterUnlockB = 0U;  /* M voltou à base após soltar B */
volatile uint32_t xStartedWhileHBlocked = 0U;
volatile uint32_t hMisses = 0U;
volatile uint32_t hMaxResponseUs = 0U;
volatile uint32_t xMisses = 0U;
volatile uint32_t mMisses = 0U;
volatile uint32_t lMisses = 0U;
volatile uint32_t minStackFree = 0xFFFFFFFFU;

namespace {

constexpr uint32_t msToTicks(uint32_t ms) {
    return (ms * rtos::TICKS_PER_SEC) / 1000U;
}

rtos::Mutex mutexA;
rtos::Mutex mutexB;

rtos::PeriodicTask taskL;  std::array<uint32_t, 256> stackL;
rtos::PeriodicTask taskM;  std::array<uint32_t, 256> stackM;
rtos::PeriodicTask taskH;  std::array<uint32_t, 256> stackH;
rtos::PeriodicTask taskX;  std::array<uint32_t, 256> stackX;
rtos::Thread monitor;      std::array<uint32_t, 256> stackMonitor;

uint64_t cyclesPerUs() {
    return rtos::OS_cyclesPerTick() / (1000000U / rtos::TICKS_PER_SEC);
}

void burnUs(uint32_t us) {
    rtos::Thread const *self = rtos::OS_currentThread();
    uint64_t const target = self->cpuCycles() + us * cyclesPerUs();
    while (self->cpuCycles() < target) {
    }
}

/* Thread está na urgência base (sem herança)? */
bool atBase(rtos::Thread const &t) {
    return !t.isInheriting() && (t.effectiveDeadline() == t.deadline());
}

void jobL(void *) {
    bool sawM = false;
    bool sawH = false;
    mutexA.lock();
    for (uint32_t i = 0U; i < 60U; ++i) {          /* 60 ms em fatias de 1 ms */
        burnUs(1000U);
        rtos::Thread const &l = taskL.thread();
        if (l.isInheriting()) {
            if (l.effectiveDeadline() == taskM.thread().deadline()) {
                sawM = true;
            }
            if (l.effectiveDeadline() == taskH.thread().deadline()) {
                sawH = true;                        /* herança transitiva */
            }
        }
    }
    mutexA.unlock();
    if (atBase(taskL.thread())) {
        lRestoredAfterUnlockA = lRestoredAfterUnlockA + 1U;
    }
    if (sawM) {
        lSawMDeadline = lSawMDeadline + 1U;
    }
    if (sawH) {
        lSawHDeadline = lSawHDeadline + 1U;
    }
}

void jobM(void *) {
    mutexB.lock();
    mutexA.lock();                                  /* bloqueia em L, segurando B */
    burnUs(5000U);
    mutexA.unlock();
    rtos::Thread const &m = taskM.thread();
    /* ainda detém B e H espera B: deve continuar herdando o deadline de H */
    if (m.isInheriting() && (m.effectiveDeadline() == taskH.thread().deadline())) {
        mStillInheritsAfterA = mStillInheritsAfterA + 1U;
    }
    burnUs(2000U);
    mutexB.unlock();
    if (atBase(m)) {
        mRestoredAfterUnlockB = mRestoredAfterUnlockB + 1U;
    }
}

void jobH(void *) {
    burnUs(1000U);
    mutexB.lock();                                  /* bloqueia em M (que espera L) */
    burnUs(5000U);
    mutexB.unlock();
    periods = periods + 1U;
}

void jobX(void *) {
    if (taskH.thread().state() == rtos::ThreadState::Blocked) {
        xStartedWhileHBlocked = xStartedWhileHBlocked + 1U;
    }
    burnUs(100000U);
}

void monitorMain() {
    rtos::PeriodicTask const *const all[4] = {&taskL, &taskM, &taskH, &taskX};
    for (;;) {
        rtos::OS_delay(msToTicks(100U));
        hMisses = taskH.stats().misses;
        hMaxResponseUs = taskH.stats().maxResponseUs;
        xMisses = taskX.stats().misses;
        mMisses = taskM.stats().misses;
        lMisses = taskL.stats().misses;
        for (auto const *t : all) {
            uint32_t const f = t->thread().stackFreeWords();
            if (f < minStackFree) {
                minStackFree = f;
            }
        }
    }
}

} // namespace

void app::start() {
    rtos::trace::nameResource(&mutexA, "mutexA");
    rtos::trace::nameResource(&mutexB, "mutexB");

    using Cfg = rtos::PeriodicTask::Config;
    uint32_t const T = msToTicks(1000U);
    taskL.start(&jobL, nullptr, Cfg{T, msToTicks(1000U), 0U}, stackL, "L_low");
    taskM.start(&jobM, nullptr, Cfg{T, msToTicks(500U), msToTicks(10U)}, stackM, "M_mid");
    taskH.start(&jobH, nullptr, Cfg{T, msToTicks(100U), msToTicks(20U)}, stackH, "H_high");
    taskX.start(&jobX, nullptr, Cfg{T, msToTicks(200U), msToTicks(30U)}, stackX, "X_interf");
    monitor.start(&monitorMain, stackMonitor, "monitor");
}

#endif /* MIROS_APP == 6 */
