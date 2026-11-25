/*
 * app_phase3.cpp — Fase 3: produtor/consumidor com buffer circular FIFO
 * (compilada com MIROS_APP=3, o padrão)
 *
 * 2 produtores e 2 consumidores compartilham rtos::BoundedFifo<uint32_t, 8>
 * (semáforos: vagas livres, itens disponíveis e mutex dos índices).
 *
 * Um supervisor alterna o regime a cada 2 s para exercitar os dois casos
 * de bloqueio passivo:
 *   FastProducers : produtores sem atraso, consumidores a cada 50 ms
 *                   -> buffer CHEIO, produtores bloqueados em notFull
 *   SlowProducers : produtores a cada 50 ms, consumidores sem atraso
 *                   -> buffer VAZIO, consumidores bloqueados em notEmpty
 *
 * Cada item = (id do produtor + 1) << 28 | número de sequência. Os
 * consumidores verificam integridade (id válido) e ordem FIFO (a sequência
 * de cada produtor só cresce). Os contadores abaixo são lidos pelo teste
 * (tests/run-phase3.ps1) e pelo GDB; cada um tem um único escritor.
 */
#include "app.h"

#if MIROS_APP == 3

#include <array>
#include <cstdint>
#include "bounded_fifo.h"
#include "miros.h"

/* ------------------------- resultados do teste ------------------------- */
volatile uint32_t produced[2] = {0U, 0U};          /* [produtor] */
volatile uint32_t consumed[2][2] = {{0U, 0U}, {0U, 0U}};  /* [consumidor][produtor] */
volatile uint32_t orderErrors = 0U;
volatile uint32_t corruptErrors = 0U;
volatile uint32_t fullWaits[2] = {0U, 0U};         /* produtor achou buffer cheio */
volatile uint32_t emptyWaits[2] = {0U, 0U};        /* consumidor achou buffer vazio */
volatile uint32_t sawProducersBlocked = 0U;        /* cheio + 2 produtores Blocked */
volatile uint32_t sawConsumersBlocked = 0U;        /* vazio + 2 consumidores Blocked */
volatile uint32_t maxUsed = 0U;
volatile uint32_t fifoUsed = 0U;                   /* amostra do supervisor */
volatile uint32_t modeSwitches = 0U;
volatile uint32_t mode = 0U;                       /* 0 = FastProducers */
volatile uint32_t minStackFree = 0xFFFFFFFFU;

namespace {

constexpr std::size_t CAPACITY = 8U;
constexpr uint32_t SLOW_TICKS = rtos::TICKS_PER_SEC / 20U;   /* 50 ms */
constexpr uint32_t MODE_TICKS = 2U * rtos::TICKS_PER_SEC;    /* 2 s */
constexpr uint32_t FAST_PRODUCERS = 0U;
constexpr uint32_t SLOW_PRODUCERS = 1U;
constexpr uint32_t SEQ_MASK = 0x0FFFFFFFU;

rtos::BoundedFifo<uint32_t, CAPACITY> fifo;

rtos::Thread producerA;  std::array<uint32_t, 256> producerAStack;
rtos::Thread producerB;  std::array<uint32_t, 256> producerBStack;
rtos::Thread consumerA;  std::array<uint32_t, 256> consumerAStack;
rtos::Thread consumerB;  std::array<uint32_t, 256> consumerBStack;
rtos::Thread supervisor; std::array<uint32_t, 256> supervisorStack;

rtos::Thread const *const allThreads[] = {
    &producerA, &producerB, &consumerA, &consumerB, &supervisor
};

constexpr uint32_t makeItem(uint32_t producer, uint32_t seq) {
    return ((producer + 1U) << 28) | (seq & SEQ_MASK);
}

template <unsigned P>
void producerMain() {
    uint32_t seq = 0U;
    for (;;) {
        if (mode == SLOW_PRODUCERS) {
            rtos::OS_delay(SLOW_TICKS);
        }
        if (fifo.freeSlots() == 0U) {
            fullWaits[P] = fullWaits[P] + 1U;   /* put() vai bloquear */
        }
        fifo.put(makeItem(P, seq));
        ++seq;
        produced[P] = seq;
    }
}

template <unsigned C>
void consumerMain() {
    uint32_t nextSeq[2] = {0U, 0U};   /* menor sequência aceitável por produtor */
    for (;;) {
        if (mode == FAST_PRODUCERS) {
            rtos::OS_delay(SLOW_TICKS);
        }
        if (fifo.used() == 0U) {
            emptyWaits[C] = emptyWaits[C] + 1U;  /* get() vai bloquear */
        }
        uint32_t const item = fifo.get();
        uint32_t const p = (item >> 28) - 1U;
        uint32_t const seq = item & SEQ_MASK;
        if (p > 1U) {
            corruptErrors = corruptErrors + 1U;
            continue;
        }
        if (seq < nextSeq[p]) {
            orderErrors = orderErrors + 1U;     /* fora de ordem ou duplicado */
        }
        nextSeq[p] = seq + 1U;
        consumed[C][p] = consumed[C][p] + 1U;
    }
}

bool bothBlocked(rtos::Thread const &a, rtos::Thread const &b) {
    return (a.state() == rtos::ThreadState::Blocked)
        && (b.state() == rtos::ThreadState::Blocked);
}

void supervisorMain() {
    uint32_t t = 0U;
    for (;;) {
        rtos::OS_delay(1U);
        ++t;

        uint32_t const used = fifo.used();
        fifoUsed = used;
        if (used > maxUsed) {
            maxUsed = used;
        }
        if ((used == CAPACITY) && bothBlocked(producerA, producerB)) {
            sawProducersBlocked = sawProducersBlocked + 1U;
        }
        if ((used == 0U) && bothBlocked(consumerA, consumerB)) {
            sawConsumersBlocked = sawConsumersBlocked + 1U;
        }

        if ((t % MODE_TICKS) == 0U) {
            mode = (mode == FAST_PRODUCERS) ? SLOW_PRODUCERS : FAST_PRODUCERS;
            modeSwitches = modeSwitches + 1U;
        }

        uint32_t minFree = minStackFree;
        for (auto const *th : allThreads) {
            uint32_t const f = th->stackFreeWords();
            if (f < minFree) {
                minFree = f;
            }
        }
        minStackFree = minFree;
    }
}

} // namespace

void app::start() {
    fifo.nameForTrace("fifo.notFull", "fifo.notEmpty", "fifo.mutex");

    producerA.start(&producerMain<0U>, producerAStack, "producerA");
    producerB.start(&producerMain<1U>, producerBStack, "producerB");
    consumerA.start(&consumerMain<0U>, consumerAStack, "consumerA");
    consumerB.start(&consumerMain<1U>, consumerBStack, "consumerB");
    supervisor.start(&supervisorMain, supervisorStack, "supervisor");
}

#endif /* MIROS_APP == 3 */
