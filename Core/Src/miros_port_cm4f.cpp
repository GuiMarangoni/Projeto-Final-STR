/*
 * miros_port_cm4f.cpp — port do kernel para ARM Cortex-M4F (STM32G474)
 *
 * Modelo de execução:
 *  - Threads rodam em modo Thread usando a pilha de processo (PSP).
 *  - ISRs (SysTick, PendSV, periféricos) usam a pilha principal (MSP).
 *  - A troca de contexto ocorre no PendSV (prioridade mínima).
 *
 * Frame de uma thread suspensa (endereços crescentes a partir de sp_):
 *
 *   sp_ ->  r4 r5 r6 r7 r8 r9 r10 r11  EXC_RETURN   (salvos por software)
 *           [s16 .. s31]                 (só se a thread usou a FPU)
 *           r0 r1 r2 r3 r12 lr pc xPSR   (salvos pelo hardware na exceção)
 *           [s0 .. s15 FPSCR reservado]  (só se a thread usou a FPU)
 *
 * O bit 4 do EXC_RETURN indica se o frame é estendido (FPU): 0 = com FPU.
 *
 * Restrição: miros_onContextSwitch() (trace) roda dentro do PendSV na MSP;
 * ela não pode usar a FPU (o contexto da thread que sai já foi salvo, mas
 * s0-s15 da que entra ainda não foram restaurados pelo hardware).
 */

#include <cstdint>
#include "miros.h"
#include "miros_port.h"
#include "qassert.h"

Q_DEFINE_THIS_FILE

namespace rtos::port {

namespace {

/* EXC_RETURN_THREAD_PSP (CMSIS, 0xFFFFFFFD): volta ao modo Thread usando
 * a PSP, com frame básico (sem FPU). */
constexpr uint32_t XPSR_THUMB = (1U << 24);

/* Destino caso a função de uma thread retorne (erro de programação). */
[[noreturn]] void threadReturnTrap() {
    Q_ERROR();
    for (;;) {
    }
}

} // namespace

void init() {
    /* PendSV na prioridade mais baixa: a troca de contexto nunca
     * interrompe uma ISR. */
    NVIC_SetPriority(PendSV_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);

    /* FPU: preservação automática + lazy stacking (valores de reset,
     * explicitados aqui porque o PendSV depende deles). */
    FPU->FPCCR |= (FPU_FPCCR_ASPEN_Msk | FPU_FPCCR_LSPEN_Msk);
}

uint32_t *initStackFrame(uint32_t *stackTop, uint32_t entry, void *arg) {
    /* AAPCS: pilha alinhada em 8 bytes */
    auto *sp = reinterpret_cast<uint32_t *>(
        reinterpret_cast<uintptr_t>(stackTop) & ~static_cast<uintptr_t>(7U));

    /* frame de exceção (desempilhado pelo hardware no retorno) */
    *(--sp) = XPSR_THUMB;                                          /* xPSR */
    *(--sp) = entry & ~1U;                                         /* PC   */
    *(--sp) = reinterpret_cast<uint32_t>(&threadReturnTrap);       /* LR   */
    *(--sp) = 0x0000000CU;                                         /* R12  */
    *(--sp) = 0x00000003U;                                         /* R3   */
    *(--sp) = 0x00000002U;                                         /* R2   */
    *(--sp) = 0x00000001U;                                         /* R1   */
    *(--sp) = reinterpret_cast<uint32_t>(arg);                     /* R0 = arg */

    /* contexto salvo por software (desempilhado pelo PendSV) */
    *(--sp) = EXC_RETURN_THREAD_PSP;                               /* EXC_RETURN */
    *(--sp) = 0x0000000BU;                                         /* R11  */
    *(--sp) = 0x0000000AU;                                         /* R10  */
    *(--sp) = 0x00000009U;                                         /* R9   */
    *(--sp) = 0x00000008U;                                         /* R8   */
    *(--sp) = 0x00000007U;                                         /* R7   */
    *(--sp) = 0x00000006U;                                         /* R6   */
    *(--sp) = 0x00000005U;                                         /* R5   */
    *(--sp) = 0x00000004U;                                         /* R4   */
    return sp;
}

} // namespace rtos::port

/* Troca de contexto. extern "C" + naked: sem prólogo/epílogo do
 * compilador; só assembly básico. Usa OS_curr/OS_next (linkage C,
 * definidos em miros.cpp); o stack pointer salvo fica no offset 0 do TCB. */
extern "C" __attribute__((naked)) void PendSV_Handler(void) {
    __asm volatile(
        "  cpsid    i                 \n"

        /* if (OS_curr != nullptr) { salva o contexto da thread atual } */
        "  ldr      r1, =OS_curr      \n"
        "  ldr      r1, [r1]          \n"
        "  cbz      r1, 1f            \n"
        "  mrs      r0, psp           \n"
        "  tst      lr, #0x10         \n"   /* frame com FPU?            */
        "  it       eq                \n"
        "  vstmdbeq r0!, {s16-s31}    \n"   /* salva s16-s31             */
        "  stmdb    r0!, {r4-r11, lr} \n"   /* salva r4-r11 + EXC_RETURN */
        "  str      r0, [r1]          \n"   /* OS_curr->sp_ = r0         */

        /* hook de trace (C, interrupções desabilitadas). Pode alterar
         * r0-r3, r12 e lr: o contexto salvo já está na pilha da thread e
         * lr é recarregado abaixo a partir da pilha da próxima. */
        "1:                           \n"
        "  bl       miros_onContextSwitch \n"

        /* OS_curr = OS_next; restaura o contexto da próxima thread */
        "  ldr      r1, =OS_next      \n"
        "  ldr      r1, [r1]          \n"
        "  ldr      r2, =OS_curr      \n"
        "  str      r1, [r2]          \n"
        "  ldr      r0, [r1]          \n"   /* r0 = OS_next->sp_         */
        "  ldmia    r0!, {r4-r11, lr} \n"
        "  tst      lr, #0x10         \n"
        "  it       eq                \n"
        "  vldmiaeq r0!, {s16-s31}    \n"
        "  msr      psp, r0           \n"
        "  isb                        \n"
        "  cpsie    i                 \n"
        "  bx       lr                \n"   /* retorna usando PSP        */
    );
}
