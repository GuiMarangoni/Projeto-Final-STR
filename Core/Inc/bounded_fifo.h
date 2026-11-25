/*
 * bounded_fifo.h — buffer circular FIFO limitado e seguro entre threads
 * (problema produtor/consumidor, Fase 3)
 *
 * Três semáforos do kernel:
 *   notFull_  : vagas livres (inicia em N)  -> produtor bloqueia se cheio
 *   notEmpty_ : itens disponíveis (inicia 0)-> consumidor bloqueia se vazio
 *   mutex_    : exclusão mútua sobre buf_, head_ e tail_ (semáforo binário)
 *
 * A ordem "vaga/item primeiro, mutex depois" evita deadlock: uma thread
 * nunca bloqueia esperando vaga/item enquanto segura o mutex.
 * Sem alocação dinâmica; put()/get() bloqueiam de forma passiva (a thread
 * sai do readySet), portanto não podem ser chamados de ISR.
 */
#ifndef INC_BOUNDED_FIFO_H_
#define INC_BOUNDED_FIFO_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include "miros.h"
#include "miros_trace.h"

namespace rtos {

template <typename T, std::size_t N>
class BoundedFifo {
    static_assert(N > 0U, "capacidade deve ser > 0");

public:
    constexpr BoundedFifo() = default;
    BoundedFifo(BoundedFifo const &) = delete;
    BoundedFifo &operator=(BoundedFifo const &) = delete;

    /* Insere no fim; bloqueia enquanto o buffer estiver cheio. */
    void put(T const &item) {
        notFull_.wait();            /* reserva uma vaga (ou bloqueia) */
        mutex_.wait();              /* seção crítica: índices e dados */
        buf_[head_] = item;
        head_ = next(head_);
        mutex_.signal();
        notEmpty_.signal();         /* publica o item (acorda consumidor) */
    }

    /* Remove do início; bloqueia enquanto o buffer estiver vazio. */
    T get() {
        notEmpty_.wait();           /* reserva um item (ou bloqueia) */
        mutex_.wait();
        T item = buf_[tail_];
        tail_ = next(tail_);
        mutex_.signal();
        notFull_.signal();          /* libera a vaga (acorda produtor) */
        return item;
    }

    static constexpr std::size_t capacity() { return N; }

    /* Nomes dos três semáforos no trace (strings estáticas). */
    void nameForTrace(char const *notFull, char const *notEmpty,
                      char const *mutex) const {
        trace::nameResource(&notFull_, notFull);
        trace::nameResource(&notEmpty_, notEmpty);
        trace::nameResource(&mutex_, mutex);
    }

    /* Itens publicados ainda não reservados por consumidores (instantâneo). */
    uint32_t used() const { return notEmpty_.count(); }

    /* Vagas ainda não reservadas por produtores (instantâneo). */
    uint32_t freeSlots() const { return notFull_.count(); }

private:
    static constexpr std::size_t next(std::size_t i) {
        return (i + 1U == N) ? 0U : (i + 1U);
    }

    std::array<T, N> buf_{};
    std::size_t head_ = 0U;         /* próxima posição de escrita */
    std::size_t tail_ = 0U;         /* próxima posição de leitura */
    Semaphore notFull_{static_cast<uint32_t>(N), static_cast<uint32_t>(N)};
    Semaphore notEmpty_{0U, static_cast<uint32_t>(N)};
    Semaphore mutex_{1U, 1U};
};

} // namespace rtos

#endif /* INC_BOUNDED_FIFO_H_ */
