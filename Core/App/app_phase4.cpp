/*
 * app_phase4.cpp — Fase 4: tarefas periódicas + escalonador EDF
 * (compilada com MIROS_APP=4; MIROS_SCHED_EDF=0 troca para RM)
 *
 * Conjunto de tarefas (tick = 10 ms), deadline = período:
 *   tau1: T =  50 ms, C = 25 ms   (U = 0,500)
 *   tau2: T =  80 ms, C = 35 ms   (U = 0,4375)
 *   tau3: T = 200 ms, C =  5 ms   (U = 0,025)      U total = 0,9625
 *
 * EDF: U <= 1  =>  escalonável, nenhuma perda de deadline esperada.
 * RM : U > 0,780 (limite de Liu & Layland p/ 3 tarefas) e a análise de
 *      tempo de resposta dá R2 = 35 + ceil(R2/50)*25 = 85 ms > 80 ms
 *      =>  tau2 perde deadlines sob RM.
 *
 * A carga de cada job é simulada consumindo exatamente C de tempo de CPU
 * DA PRÓPRIA THREAD (Thread::cpuCycles), então preempções não alteram C.
 *
 * Além das tarefas de tempo real:
 *   background : thread comum (sem deadline) — usa a CPU que sobra
 *   reporter   : thread comum acordada a cada 1 s por um SoftTimer (fila
 *                de temporizadores do kernel) via semáforo; publica a
 *                utilização medida de cada tarefa.
 */
#include "app.h"

#if MIROS_APP == 4

#include <array>
#include <cstdint>
#include "miros.h"

/* ------------------------- resultados do teste ------------------------- */
struct TaskResult {
    uint32_t jobs;
    uint32_t misses;
    uint32_t maxResponseUs;
    uint32_t maxLatenessUs;
    uint32_t cpuPermille;        /* utilização medida no último segundo */
};
volatile TaskResult taskResult[3] = {};
volatile uint32_t backgroundPermille = 0U;
volatile uint32_t idlePermille = 0U;
volatile uint32_t reports = 0U;
volatile uint32_t reportTick = 0U;        /* tick do último instantâneo */
volatile uint32_t backgroundLoops = 0U;
volatile uint32_t schedPolicyEdf = 0xFFFFFFFFU;  /* gravada em app::start() */
volatile uint32_t minStackFree = 0xFFFFFFFFU;

namespace {

constexpr uint32_t msToTicks(uint32_t ms) {
    return (ms * rtos::TICKS_PER_SEC) / 1000U;
}

struct TaskSpec {
    char const *name;
    uint32_t periodMs;
    uint32_t wcetUs;
};
constexpr TaskSpec SPECS[3] = {
    {"tau1",  50U, 25000U},
    {"tau2",  80U, 35000U},
    {"tau3", 200U,  5000U},
};

rtos::PeriodicTask tasks[3];
std::array<uint32_t, 256> taskStacks[3];

rtos::Thread background;  std::array<uint32_t, 256> backgroundStack;
rtos::Thread reporter;    std::array<uint32_t, 256> reporterStack;

rtos::Semaphore reportSem{0U, 1U};
rtos::SoftTimer reportTimer;

/* Consome 'us' microssegundos de CPU da thread corrente. */
void burnUs(uint32_t us) {
    rtos::Thread const *self = rtos::OS_currentThread();
    uint64_t const cyclesPerUs =
        rtos::OS_cyclesPerTick() / (1000000U / rtos::TICKS_PER_SEC);
    uint64_t const target = self->cpuCycles() + us * cyclesPerUs;
    while (self->cpuCycles() < target) {
    }
}

void job(void *ctx) {
    auto const *spec = static_cast<TaskSpec const *>(ctx);
    burnUs(spec->wcetUs);
}

void backgroundMain() {
    for (;;) {
        backgroundLoops = backgroundLoops + 1U;
    }
}

/* Utilização = delta de ciclos de CPU / delta de tempo (por mil). */
void reporterMain() {
    uint64_t lastCycles[5] = {};
    uint64_t lastNow = rtos::OS_getCycles();
    rtos::Thread const *watched[5] = {
        &tasks[0].thread(), &tasks[1].thread(), &tasks[2].thread(),
        &background, rtos::OS_threadAt(0U) /* idle */
    };
    for (;;) {
        reportSem.wait();               /* acordada pelo SoftTimer (1 s) */
        /* o reporter é uma thread comum: só roda nas sobras de CPU, então o
         * instantâneo pode ocorrer bem depois do disparo do temporizador */
        reportTick = rtos::OS_getTicks();
        uint64_t const now = rtos::OS_getCycles();
        uint64_t const span = now - lastNow;
        lastNow = now;
        uint32_t permille[5];
        for (uint32_t i = 0U; i < 5U; ++i) {
            uint64_t const c = watched[i]->cpuCycles();
            permille[i] = static_cast<uint32_t>(((c - lastCycles[i]) * 1000U) / span);
            lastCycles[i] = c;
        }
        for (uint32_t i = 0U; i < 3U; ++i) {
            auto const &st = tasks[i].stats();
            taskResult[i].jobs = st.jobs;
            taskResult[i].misses = st.misses;
            taskResult[i].maxResponseUs = st.maxResponseUs;
            taskResult[i].maxLatenessUs = st.maxLatenessUs;
            taskResult[i].cpuPermille = permille[i];
        }
        backgroundPermille = permille[3];
        idlePermille = permille[4];

        uint32_t minFree = minStackFree;
        for (uint32_t i = 0U; i < 4U; ++i) {
            uint32_t const f = watched[i]->stackFreeWords();
            if (f < minFree) {
                minFree = f;
            }
        }
        minStackFree = minFree;
        reports = reports + 1U;
    }
}

void onReportTimer(void *) {
    reportSem.signal();                 /* contexto da ISR do tick */
}

} // namespace

void app::start() {
    schedPolicyEdf = rtos::SCHED_EDF ? 1U : 0U;
    for (uint32_t i = 0U; i < 3U; ++i) {
        rtos::PeriodicTask::Config const cfg{msToTicks(SPECS[i].periodMs), 0U, 0U};
        tasks[i].start(&job, const_cast<TaskSpec *>(&SPECS[i]), cfg,
                       taskStacks[i], SPECS[i].name);
    }
    background.start(&backgroundMain, backgroundStack, "background");
    reporter.start(&reporterMain, reporterStack, "reporter");
    reportTimer.start(rtos::TICKS_PER_SEC, rtos::TICKS_PER_SEC, &onReportTimer, nullptr);
}

#endif /* MIROS_APP == 4 */
