/*
 * miros_trace.h — pontos de instrumentação (trace) do kernel
 *
 * O núcleo chama apenas estes hooks; a implementação concreta (SEGGER
 * SystemView sobre UART) fica em Core/Trace/miros_trace_sysview.cpp.
 * Com MIROS_TRACE = 0 todos os hooks são funções inline vazias.
 */
#ifndef INC_MIROS_TRACE_H_
#define INC_MIROS_TRACE_H_

#include <cstdint>

#ifndef MIROS_TRACE
#define MIROS_TRACE 0
#endif

namespace rtos {
class Thread;
class Semaphore;
enum class ThreadState : uint8_t;
}

namespace rtos::trace {

/* Chamadas de API do kernel registradas como eventos (IDs do módulo
 * "MiROS" no SystemView: ver a descrição em miros_trace_sysview.cpp). */
enum class Api : uint32_t {
    Yield      = 0,
    Delay      = 1,   /* parâmetro: ticks */
    SemWait    = 2,   /* parâmetro: endereço do semáforo */
    SemSignal  = 3,
    SemTryWait = 4,
    JobStart   = 5,   /* PeriodicTask: início do job (nº do job); o retorno
                         traz o tempo de resposta em µs */
    DeadlineMiss = 6, /* PeriodicTask: job terminou após o deadline (atraso µs) */
    MutexLock    = 7, /* parâmetro: endereço do mutex */
    MutexUnlock  = 8,
    PipInherit   = 9, /* parâmetro: thread que passou a herdar urgência */
    PipRestore   = 10,/* parâmetro: thread que voltou à urgência base */
};
inline constexpr uint32_t API_COUNT = 11U;

#if MIROS_TRACE

void init();                                    /* em OS_init() */
void threadCreate(Thread const *t);
void threadReady(Thread const *t);              /* entrou no estado Ready */
void threadNotReady(Thread const *t, ThreadState why);   /* Delayed/Blocked */
void contextSwitch(Thread const *next, bool isIdle);     /* no PendSV */
void isrEnter();
void isrExit();
void apiCall(Api id, uint32_t param);
void apiReturn(Api id, uint32_t result);
/* Dá nome a um objeto (ex.: semáforo) para exibição no trace. O nome é
 * guardado e reenviado sempre que a gravação (re)começa. */
void nameResource(void const *obj, char const *name);

#else

inline void init() {}
inline void threadCreate(Thread const *) {}
inline void threadReady(Thread const *) {}
inline void threadNotReady(Thread const *, ThreadState) {}
inline void contextSwitch(Thread const *, bool) {}
inline void isrEnter() {}
inline void isrExit() {}
inline void apiCall(Api, uint32_t) {}
inline void apiReturn(Api, uint32_t) {}
inline void nameResource(void const *, char const *) {}

#endif

} // namespace rtos::trace

#endif /* INC_MIROS_TRACE_H_ */
