/*
 * app_phase5.cpp — Fase 5: inversão de prioridade e Protocolo de Herança
 * de Prioridade (PIP) no próprio kernel (compilada com MIROS_APP=5)
 *
 * MIROS_PIP=1 (padrão): o recurso compartilhado é um rtos::Mutex (PIP).
 * MIROS_PIP=0         : o recurso é um semáforo binário simples
 *                       (rtos::Semaphore{1,1}), SEM protocolo.
 *
 * Três tarefas periódicas (EDF, período 1 s, tick 10 ms):
 *   L  (baixa urgência)  : D = 1000 ms, fase 0     — usa o recurso por 60 ms
 *   H  (alta urgência)   : D =  100 ms, fase 10 ms — 2 ms de CPU e depois
 *                          precisa do recurso por 5 ms
 *   M  (urgência média)  : D =  300 ms, fase 20 ms — 150 ms de CPU, sem recurso
 *
 * Sem protocolo: L pega o recurso; H chega, preempta L e bloqueia no
 * recurso; M chega e, sendo mais urgente que L, preempta L — H fica
 * bloqueada também por todo o M (inversão de prioridade ILIMITADA):
 * bloqueio ~200 ms, H perde o deadline de 100 ms em todo período.
 *
 * Com PIP: ao bloquear, H faz L herdar seu deadline; M não preempta L; H
 * fica bloqueada só pelo restante da seção crítica de L (~50 ms) e cumpre
 * o deadline. M e L também cumprem os seus.
 */
#include "app.h"

#if MIROS_APP == 5

#include <array>
#include <cstdint>
#include "miros.h"
#include "miros_trace.h"

#ifndef MIROS_PIP
#define MIROS_PIP 1
#endif

/* ------------------------- resultados do teste ------------------------- */
struct TaskResult {
    uint32_t jobs;
    uint32_t misses;
    uint32_t maxResponseUs;
    uint32_t maxLatenessUs;
};
volatile TaskResult result[3] = {};          /* [0] = H, [1] = M, [2] = L */
volatile uint32_t pipEnabled = 0xFFFFFFFFU;  /* gravada em app::start() */
volatile uint32_t hBlockCount = 0U;          /* vezes que H esperou o recurso */
volatile uint32_t hMaxBlockUs = 0U;          /* maior tempo de bloqueio de H */
volatile uint32_t hLastBlockUs = 0U;
volatile uint32_t mStartedWhileHBlocked = 0U;/* M começou com H bloqueada */
volatile uint32_t lInheritedInCs = 0U;       /* L herdou urgência na seção crítica */
volatile uint32_t minStackFree = 0xFFFFFFFFU;

namespace {

constexpr uint32_t msToTicks(uint32_t ms) {
    return (ms * rtos::TICKS_PER_SEC) / 1000U;
}

/* --------------------------- recurso -------------------------------- */
#if MIROS_PIP
rtos::Mutex resource;
void acquire() { resource.lock(); }
void release() { resource.unlock(); }
#else
rtos::Semaphore resource{1U, 1U};          /* semáforo binário simples */
void acquire() { resource.wait(); }
void release() { resource.signal(); }
#endif

rtos::PeriodicTask taskH;  std::array<uint32_t, 256> stackH;
rtos::PeriodicTask taskM;  std::array<uint32_t, 256> stackM;
rtos::PeriodicTask taskL;  std::array<uint32_t, 256> stackL;
rtos::Thread monitor;      std::array<uint32_t, 256> stackMonitor;

uint64_t cyclesPerUs() {
    return rtos::OS_cyclesPerTick() / (1000000U / rtos::TICKS_PER_SEC);
}

/* Consome 'us' microssegundos de CPU da thread corrente. */
void burnUs(uint32_t us) {
    rtos::Thread const *self = rtos::OS_currentThread();
    uint64_t const target = self->cpuCycles() + us * cyclesPerUs();
    while (self->cpuCycles() < target) {
    }
}

void jobH(void *) {
    burnUs(2000U);
    uint64_t const t0 = rtos::OS_getCycles();
    acquire();                               /* pode bloquear (L detém) */
    uint32_t const blockUs =
        static_cast<uint32_t>((rtos::OS_getCycles() - t0) / cyclesPerUs());
    if (blockUs > 1000U) {
        hBlockCount = hBlockCount + 1U;
    }
    hLastBlockUs = blockUs;
    if (blockUs > hMaxBlockUs) {
        hMaxBlockUs = blockUs;
    }
    burnUs(5000U);                           /* seção crítica de H */
    release();
}

void jobM(void *) {
    if (taskH.thread().state() == rtos::ThreadState::Blocked) {
        mStartedWhileHBlocked = mStartedWhileHBlocked + 1U;
    }
    burnUs(150000U);                         /* não usa o recurso */
}

void jobL(void *) {
    acquire();
    burnUs(60000U);                          /* seção crítica longa */
    if (taskL.thread().isInheriting()) {
        lInheritedInCs = lInheritedInCs + 1U;   /* só com PIP */
    }
    release();
    burnUs(5000U);
}

/* Thread comum: publica as estatísticas das tarefas a cada 100 ms. */
void monitorMain() {
    rtos::PeriodicTask const *const tasks[3] = {&taskH, &taskM, &taskL};
    for (;;) {
        rtos::OS_delay(msToTicks(100U));
        for (uint32_t i = 0U; i < 3U; ++i) {
            auto const &st = tasks[i]->stats();
            result[i].jobs = st.jobs;
            result[i].misses = st.misses;
            result[i].maxResponseUs = st.maxResponseUs;
            result[i].maxLatenessUs = st.maxLatenessUs;
            uint32_t const f = tasks[i]->thread().stackFreeWords();
            if (f < minStackFree) {
                minStackFree = f;
            }
        }
    }
}

} // namespace

void app::start() {
    pipEnabled = MIROS_PIP;
    rtos::trace::nameResource(&resource, MIROS_PIP ? "resource(PIP mutex)"
                                                   : "resource(bin. semaphore)");

    using Cfg = rtos::PeriodicTask::Config;
    taskL.start(&jobL, nullptr, Cfg{msToTicks(1000U), msToTicks(1000U), 0U},
                stackL, "L_low");
    taskH.start(&jobH, nullptr, Cfg{msToTicks(1000U), msToTicks(100U), msToTicks(10U)},
                stackH, "H_high");
    taskM.start(&jobM, nullptr, Cfg{msToTicks(1000U), msToTicks(300U), msToTicks(20U)},
                stackM, "M_mid");
    monitor.start(&monitorMain, stackMonitor, "monitor");
}

#endif /* MIROS_APP == 5 */
