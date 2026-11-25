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
 * Fase 1 (extensões): TCB como classe, yield() cooperativo, semáforo com
 * fila FIFO de bloqueio, estados explícitos de thread e preempção por tick
 * opcional (MIROS_PREEMPTIVE). Escalonamento: round-robin entre prontas.
 */
#include <cstddef>
#include <cstdint>
#include "miros.h"
#include "miros_port.h"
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
} // namespace

/* Estado interno do kernel. Todas as funções devem ser chamadas com as
 * interrupções desabilitadas (dentro de port::CriticalSection). */
class Kernel {
public:
    static void add(Thread *t, ThreadHandler handler, std::span<uint32_t> stack);
    static void sched();
    static void tick();
    static void makeReady(Thread *t);
    static void makeNotReady(Thread *t, ThreadState newState);
    static void delay(Thread *t, uint32_t ticks) {
        t->timeout_ = ticks;
        makeNotReady(t, ThreadState::Delayed);
    }

    /* Um evento (semáforo, timeout) tornou uma thread pronta. No round-robin
     * não há prioridade: só troca se a CPU estiver com a idle. */
    static void onThreadReady() {
        if (OS_next == &idleThread) {
            sched();
        }
    }

    static Thread *idle() { return &idleThread; }
    static uint32_t ticks() { return tickCtr_; }

private:
    static uint32_t bit(Thread const *t) { return 1U << (t->id_ - 1U); }

    static Thread *threads_[MAX_THREADS + 1U];  /* [0] = idle */
    static uint32_t readySet_;                  /* bit (id-1) = pronta */
    static uint8_t threadNum_;                  /* threads registradas */
    static uint8_t lastIdx_;                    /* última escolhida (RR) */
    static volatile uint32_t tickCtr_;
};

Thread *Kernel::threads_[MAX_THREADS + 1U];
uint32_t Kernel::readySet_;
uint8_t Kernel::threadNum_;
uint8_t Kernel::lastIdx_;
volatile uint32_t Kernel::tickCtr_;

void Kernel::add(Thread *t, ThreadHandler handler, std::span<uint32_t> stack) {
    static_assert(offsetof(Thread, sp_) == 0U,
                  "PendSV_Handler exige sp_ no offset 0 do TCB");
    Q_REQUIRE(threadNum_ < Q_DIM(threads_));

    /* pré-preenche a pilha para medir a marca d'água de uso */
    for (uint32_t &w : stack) {
        w = STACK_FILL;
    }
    t->stack_ = stack;
    t->sp_ = port::initStackFrame(stack.data() + stack.size(), handler);
    t->id_ = threadNum_;
    t->timeout_ = 0U;
    t->nextWaiter_ = nullptr;
    threads_[threadNum_] = t;
    ++threadNum_;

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
    }
}

void Kernel::makeNotReady(Thread *t, ThreadState newState) {
    Q_REQUIRE(t != &idleThread);
    t->state_ = newState;
    readySet_ &= ~bit(t);
}

/* Escolhe a próxima thread (round-robin entre as prontas; idle se nenhuma)
 * e, se for diferente da atual, solicita a troca de contexto. */
void Kernel::sched() {
    Thread *next;
    if (readySet_ == 0U) {
        next = &idleThread;
    } else {
        uint8_t idx = lastIdx_;
        do {
            ++idx;
            if (idx >= threadNum_) {
                idx = 1U;
            }
        } while ((readySet_ & (1U << (idx - 1U))) == 0U);
        lastIdx_ = idx;
        next = threads_[idx];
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

/* Processa os timeouts de OS_delay() (um tick). */
void Kernel::tick() {
    tickCtr_ = tickCtr_ + 1U;
    for (uint8_t n = 1U; n < threadNum_; ++n) {
        Thread *t = threads_[n];
        if (t->state_ == ThreadState::Delayed) {
            --t->timeout_;
            if (t->timeout_ == 0U) {
                makeReady(t);
            }
        }
    }
}

/* ======================= Thread ======================= */
void Thread::start(ThreadHandler handler, std::span<uint32_t> stack) {
    Q_REQUIRE(handler != nullptr);
    Q_REQUIRE(stack.size() >= MIN_STACK_WORDS);
    Q_REQUIRE(state_ == ThreadState::Dormant);

    port::CriticalSection cs;
    Kernel::add(this, handler, stack);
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

bool Semaphore::tryWait() {
    port::CriticalSection cs;
    if (count_ > 0U) {
        count_ = count_ - 1U;
        return true;
    }
    return false;
}

void Semaphore::signal() {
    port::CriticalSection cs;
    Thread *t = dequeue();
    if (t != nullptr) {
        Kernel::makeReady(t);
        Kernel::onThreadReady();
    } else if (count_ < max_) {
        count_ = count_ + 1U;
    }
}

/* ===================== API do kernel ===================== */
void OS_init(std::span<uint32_t> idleStack) {
    idleThread.start([] {
        for (;;) {
            OS_onIdle();
        }
    }, idleStack);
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
    port::CriticalSection cs;
    Kernel::sched();  /* round-robin: passa a vez à próxima pronta */
}

void OS_delay(uint32_t ticks) {
    Q_REQUIRE(ticks > 0U);          /* 0 bloquearia a thread para sempre */
    Q_REQUIRE(!port::inIsr());
    Q_REQUIRE(port::irqEnabled());

    port::CriticalSection cs;
    Thread *curr = OS_curr;
    Q_REQUIRE(curr != Kernel::idle());
    Kernel::delay(curr, ticks);
    Kernel::sched();
}

Thread const *OS_currentThread() {
    return OS_curr;
}

uint32_t OS_getTicks() {
    return Kernel::ticks();
}

void OS_tickIsr() {
    port::CriticalSection cs;
    Kernel::tick();
    if constexpr (PREEMPTIVE) {
        if (OS_curr != nullptr) {
            Kernel::sched();        /* time-slicing round-robin */
        }
    } else {
        Kernel::onThreadReady();    /* só sai da idle */
    }
}

} // namespace rtos
