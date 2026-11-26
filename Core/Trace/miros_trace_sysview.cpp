/*
 * miros_trace_sysview.cpp — implementação dos hooks de trace do kernel
 * com SEGGER SystemView (target sources V4.12.0).
 *
 * Mapeamento kernel -> SystemView:
 *   Thread::start           -> OnTaskCreate (+ lista de tarefas no START)
 *   thread fica Ready        -> OnTaskStartReady
 *   thread Delayed/Blocked   -> OnTaskStopReady (causa 1 = delay, 2 = semáforo)
 *   PendSV (troca efetiva)   -> OnTaskStartExec / OnIdle
 *   SysTick_Handler          -> RecordEnterISR / RecordExitISR[ToScheduler]
 *   API (chamada + retorno)  -> eventos 32 + trace::Api, nomeados pelo
 *                               arquivo de descrição SYSVIEW_MiROS.txt
 *
 * Timestamp: ciclos de CPU (170 MHz) = uwTick * (LOAD + 1) + (LOAD - VAL).
 */
#include "miros_trace.h"   /* define MIROS_TRACE (0 se não definido) */

/* Só compila com MIROS_TRACE=1 (build CMake). */
#if MIROS_TRACE

#include <cstdint>
#include "stm32g4xx.h"     /* CMSIS + HAL (uwTick) */
#include "bsp.h"
#include "miros.h"
#include "sysview_uart.h"
#include "SEGGER_SYSVIEW.h"

namespace rtos::trace {

namespace {

/* Causas de OnTaskStopReady (exibidas pelo SystemView) */
constexpr unsigned CAUSE_DELAY     = 1U;
constexpr unsigned CAUSE_SEMAPHORE = 2U;

/* Eventos de API: IDs absolutos 32 + trace::Api, a faixa que os RTOS
 * integrados ao SystemView usam (o FreeRTOS usa apiID_OFFSET = 32). Os
 * nomes vêm do arquivo de descrição tools/SYSVIEW_MiROS.txt, que o
 * SystemView carrega pela descrição do sistema ("O=MiROS"), instalado na
 * pasta Description do SystemView.
 * Não se usam módulos (SEGGER_SYSVIEW_RegisterModule): o SystemView 4.10b
 * pedia as descrições de módulo sem parar (~9 vezes/s) e nunca as aplicava. */
constexpr U32 API_ID_OFFSET = 32U;
static_assert(API_ID_OFFSET + API_COUNT <= 512U, "eventos de API invadem a faixa de módulos");

constexpr U32 eventId(Api id) {
    return API_ID_OFFSET + static_cast<U32>(id);
}

inline U32 taskId(Thread const *t) {
    return reinterpret_cast<U32>(t);
}

/* Registro de nomes de recursos (semáforos etc.), reenviado a cada START. */
struct NamedResource {
    void const *obj;
    char const *name;
};
NamedResource resources[16];
uint32_t resourceCount = 0U;

void sendResourceNames() {
    for (uint32_t i = 0U; i < resourceCount; ++i) {
        SEGGER_SYSVIEW_NameResource(reinterpret_cast<U32>(resources[i].obj),
                                    resources[i].name);
    }
}

/* Tempo do sistema em microssegundos (tick do kernel = 10 ms). */
U64 getTimeUs() {
    return static_cast<U64>(uwTick) * (1000000U / TICKS_PER_SEC);
}

/* Envia nome, pilha e "prioridade" (id) de cada thread (exceto a idle,
 * que o SystemView representa pelo evento OnIdle). */
void sendTaskList() {
    uint32_t const n = OS_threadCount();
    for (uint32_t i = 1U; i < n; ++i) {
        Thread const *t = OS_threadAt(i);
        auto const stk = t->stack();
        SEGGER_SYSVIEW_TASKINFO info{};
        info.TaskID     = taskId(t);
        info.sName      = t->name();
        /* "Prio" no SystemView: período (ticks) das threads de tempo real;
         * 0 para threads comuns (round-robin) */
        info.Prio       = t->isRealTime() ? t->period() : 0U;
        info.StackBase  = reinterpret_cast<U32>(stk.data());
        info.StackSize  = static_cast<U32>(stk.size_bytes());
        info.StackUsage = static_cast<U32>((stk.size() - t->stackFreeWords()) * 4U);
        SEGGER_SYSVIEW_SendTaskInfo(&info);
    }
    sendResourceNames();    /* chamada no START: nomes dos recursos também */
}

void sendSysDesc() {
    SEGGER_SYSVIEW_SendSysDesc("N=MiROS STR,D=STM32G474RE,O=MiROS,C=Cortex-M4F");
    SEGGER_SYSVIEW_SendSysDesc("I#15=SysTick");
}

SEGGER_SYSVIEW_OS_API const osApi = { &getTimeUs, &sendTaskList };

} // namespace

void init() {
    SEGGER_SYSVIEW_Init(bsp::SYSCLK_HZ, bsp::SYSCLK_HZ, &osApi, &sendSysDesc);
    SEGGER_SYSVIEW_SetRAMBase(SRAM1_BASE);
    sysview_uart::init();
}

void threadCreate(Thread const *t) {
    SEGGER_SYSVIEW_OnTaskCreate(taskId(t));
}

void threadReady(Thread const *t) {
    SEGGER_SYSVIEW_OnTaskStartReady(taskId(t));
}

void threadNotReady(Thread const *t, ThreadState why) {
    SEGGER_SYSVIEW_OnTaskStopReady(taskId(t),
        (why == ThreadState::Delayed) ? CAUSE_DELAY : CAUSE_SEMAPHORE);
}

void contextSwitch(Thread const *next, bool isIdle) {
    if (isIdle) {
        SEGGER_SYSVIEW_OnIdle();
    } else {
        SEGGER_SYSVIEW_OnTaskStartExec(taskId(next));
    }
}

void isrEnter() {
    SEGGER_SYSVIEW_RecordEnterISR();
}

void isrExit() {
    if ((SCB->ICSR & SCB_ICSR_PENDSVSET_Msk) != 0U) {
        SEGGER_SYSVIEW_RecordExitISRToScheduler();  /* vai trocar de thread */
    } else {
        SEGGER_SYSVIEW_RecordExitISR();
    }
}

void apiCall(Api id, uint32_t param) {
    U32 const evt = eventId(id);
    if (id == Api::Yield) {
        SEGGER_SYSVIEW_RecordVoid(evt);
    } else if ((id == Api::PipInherit) || (id == Api::PipRestore)) {
        /* %t no SystemView: o ID da tarefa no formato "encolhido" */
        SEGGER_SYSVIEW_RecordU32(evt, SEGGER_SYSVIEW_ShrinkId(param));
    } else {
        SEGGER_SYSVIEW_RecordU32(evt, param);
    }
}

void nameResource(void const *obj, char const *name) {
    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
    if (resourceCount < (sizeof(resources) / sizeof(resources[0]))) {
        resources[resourceCount] = NamedResource{obj, name};
        ++resourceCount;
    }
    __set_PRIMASK(primask);
    SEGGER_SYSVIEW_NameResource(reinterpret_cast<U32>(obj), name);  /* se gravando */
}

void apiReturn(Api id, uint32_t result) {
    SEGGER_SYSVIEW_RecordEndCallU32(eventId(id), result);
}

} // namespace rtos::trace

/* Timestamp em ciclos de CPU a partir do SysTick (decrescente, recarga
 * LOAD). uwTick (HAL) é incrementado no início do SysTick_Handler; se a
 * interrupção do SysTick estiver pendente (ainda não atendida), conta-se a
 * volta extra e relê-se VAL. */
extern "C" U32 SEGGER_SYSVIEW_X_GetTimestamp(void) {
    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
    uint32_t wraps = uwTick;
    uint32_t val = SysTick->VAL;
    if ((SCB->ICSR & SCB_ICSR_PENDSTSET_Msk) != 0U) {
        val = SysTick->VAL;
        ++wraps;
    }
    __set_PRIMASK(primask);
    uint32_t const load = SysTick->LOAD;
    return wraps * (load + 1U) + (load - val);
}

#endif /* MIROS_TRACE */
