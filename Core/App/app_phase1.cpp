/*
 * app_phase1.cpp — Aplicação de demonstração/validação da Fase 1
 * (compilada com MIROS_APP=1)
 *
 * Threads:
 *   ping / pong  : handshake por dois semáforos (bloqueio passivo + FIFO)
 *   worker       : concorrência cooperativa com OS_yield()
 *   ticker       : a cada 100 ms sinaliza 'evtSem' (OS_delay + signal)
 *   waiter       : espera 'evtSem' bloqueada (sem espera ativa)
 *   fpuA / fpuB  : verificam que o contexto da FPU (s0-s31) sobrevive a
 *                  preempções e a yields entre threads que usam a FPU
 *
 * As variáveis globais abaixo são lidas pelo teste automatizado
 * (tests/run-phase1.ps1) e podem ser observadas pelo GDB.
 */
#include "app.h"

#if MIROS_APP == 1

#include <array>
#include <cstdint>
#include "main.h"
#include "miros.h"

/* ------------------------- resultados do teste ------------------------- */
volatile uint32_t pingCount = 0U;
volatile uint32_t pongCount = 0U;
volatile uint32_t handshakeErrors = 0U;
volatile uint32_t yieldCount = 0U;
volatile uint32_t signals = 0U;
volatile uint32_t events = 0U;
volatile uint32_t waiterNotBlocked = 0U;
volatile uint32_t fpuChecks[2] = {0U, 0U};
volatile uint32_t fpuPreempted[2] = {0U, 0U};  /* giros com tick no meio */
volatile uint32_t fpuErrors = 0U;
volatile uint32_t minStackFree = 0xFFFFFFFFU;  /* menor folga de pilha (palavras) */

namespace {

/* ------------------------------ semáforos ------------------------------ */
rtos::Semaphore pingSem{0U, 1U};
rtos::Semaphore pongSem{0U, 1U};
rtos::Semaphore evtSem{0U};

/* ------------------------- threads e pilhas ---------------------------- */
rtos::Thread ping;    std::array<uint32_t, 128> pingStack;
rtos::Thread pong;    std::array<uint32_t, 128> pongStack;
rtos::Thread worker;  std::array<uint32_t, 128> workerStack;
rtos::Thread ticker;  std::array<uint32_t, 128> tickerStack;
rtos::Thread waiter;  std::array<uint32_t, 128> waiterStack;
rtos::Thread fpuA;    std::array<uint32_t, 256> fpuAStack;
rtos::Thread fpuB;    std::array<uint32_t, 256> fpuBStack;

rtos::Thread const *const allThreads[] = {
    &ping, &pong, &worker, &ticker, &waiter, &fpuA, &fpuB
};

void pingMain() {
    for (;;) {
        pingCount = pingCount + 1U;
        pongSem.signal();          /* libera o pong */
        pingSem.wait();            /* bloqueia até o pong responder */
    }
}

void pongMain() {
    for (;;) {
        pongSem.wait();
        pongCount = pongCount + 1U;
        /* invariante do handshake: pong nunca ultrapassa ping */
        if (pongCount != pingCount) {
            handshakeErrors = handshakeErrors + 1U;
        }
        pingSem.signal();
    }
}

void workerMain() {
    for (;;) {
        yieldCount = yieldCount + 1U;
        rtos::OS_yield();          /* cede a CPU voluntariamente */
    }
}

void tickerMain() {
    for (;;) {
        rtos::OS_delay(rtos::TICKS_PER_SEC / 10U);   /* 100 ms */

        /* o waiter deve estar bloqueado (passivo) no semáforo */
        if (waiter.state() != rtos::ThreadState::Blocked) {
            waiterNotBlocked = waiterNotBlocked + 1U;
        }
        signals = signals + 1U;
        evtSem.signal();

        uint32_t minFree = minStackFree;
        for (auto const *t : allThreads) {
            uint32_t const f = t->stackFreeWords();
            if (f < minFree) {
                minFree = f;
            }
        }
        minStackFree = minFree;
    }
}

void waiterMain() {
    for (;;) {
        evtSem.wait();             /* sem crédito: thread fica Blocked */
        events = events + 1U;
    }
}

/* Carrega s0-s31 com 'in', gira 'spins' iterações (dando tempo para uma
 * preempção por tick trocar para a outra thread de FPU) e grava s0-s31
 * em 'out'. Se o contexto da FPU não for preservado, out != in. */
[[gnu::noinline]] void fpuLoadSpinStore(float const *in, float *out,
                                        uint32_t spins) {
    __asm volatile(
        "  vldmia  %[in], {s0-s31}  \n"
        "1: subs   %[n], %[n], #1   \n"
        "  bne     1b               \n"
        "  vstmia  %[out], {s0-s31} \n"
        : [n] "+r"(spins)
        : [in] "r"(in), [out] "r"(out)
        : "cc", "memory",
          "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
          "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15",
          "s16", "s17", "s18", "s19", "s20", "s21", "s22", "s23",
          "s24", "s25", "s26", "s27", "s28", "s29", "s30", "s31");
}

/* Carrega s16-s31 (callee-saved), cede a CPU e confere os valores:
 * testa o salvamento de s16-s31 pelo PendSV em trocas voluntárias. */
[[gnu::noinline]] void fpuYieldCheck(float const *in, float *out) {
    __asm volatile("vldmia %[in], {s16-s31}"
                   : : [in] "r"(in)
                   : "memory",
                     "s16", "s17", "s18", "s19", "s20", "s21", "s22", "s23",
                     "s24", "s25", "s26", "s27", "s28", "s29", "s30", "s31");
    rtos::OS_yield();
    __asm volatile("vstmia %[out], {s16-s31}"
                   : : [out] "r"(out)
                   : "memory");
}

template <unsigned K>
void fpuMain() {
    std::array<float, 32> in{};
    std::array<float, 32> out{};
    for (uint32_t iter = 0U;; ++iter) {
        for (uint32_t i = 0U; i < in.size(); ++i) {
            in[i] = static_cast<float>((K + 1U) * 1000U + i + iter);
        }
        uint32_t const t0 = rtos::OS_getTicks();
        fpuLoadSpinStore(in.data(), out.data(), 300000U);
        if (rtos::OS_getTicks() != t0) {
            fpuPreempted[K] = fpuPreempted[K] + 1U;
        }
        if (out != in) {
            fpuErrors = fpuErrors + 1U;
        }

        fpuYieldCheck(&in[16], &out[16]);
        for (uint32_t i = 16U; i < 32U; ++i) {
            if (out[i] != in[i]) {
                fpuErrors = fpuErrors + 1U;
                break;
            }
        }
        fpuChecks[K] = fpuChecks[K] + 1U;
    }
}

} // namespace

void app::start() {
    ping.start(&pingMain, pingStack, "ping");
    pong.start(&pongMain, pongStack, "pong");
    worker.start(&workerMain, workerStack, "worker");
    ticker.start(&tickerMain, tickerStack, "ticker");
    waiter.start(&waiterMain, waiterStack, "waiter");
    fpuA.start(&fpuMain<0U>, fpuAStack, "fpuA");
    fpuB.start(&fpuMain<1U>, fpuBStack, "fpuB");
}

#endif /* MIROS_APP == 1 */
