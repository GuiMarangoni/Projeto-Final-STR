/*
 * sysview_uart.cpp — transporte do SEGGER SystemView pela LPUART1
 *
 * Protocolo (SEGGER_SYSVIEW_REC): o host envia "SV" + versão; o alvo
 * responde "SV" + versão e passa a enviar o conteúdo do buffer RTT do
 * SystemView. Os comandos do host (START, STOP, ...) chegam pelo RX e são
 * entregues ao buffer de descida, processado por SEGGER_SYSVIEW_IsStarted().
 *
 * O mesmo protocolo é usado pelo gravador "IP" do SystemView, por isso no
 * Renode a LPUART1 é exposta numa porta TCP (ver str-renode.resc).
 *
 * A ISR da LPUART1 NÃO é registrada no trace: cada byte enviado geraria
 * novos eventos (realimentação). Ela é a única ISR fora do trace.
 */
#include "miros_trace.h"   /* define MIROS_TRACE (0 se não definido) */

/* Só compila com MIROS_TRACE=1 (build CMake). Pela CubeIDE, que não tem os
 * includes da SEGGER configurados, este arquivo fica vazio. */
#if MIROS_TRACE

#include <cstdint>
#include "stm32g4xx.h"
#include "bsp.h"
#include "sysview_uart.h"
#include "SEGGER_SYSVIEW.h"
#include "SEGGER_SYSVIEW_REC.h"

namespace sysview_uart {

volatile Stats stats = {0U, 0U, 0U};

namespace {

constexpr uint32_t LPUART_IRQ_PRIORITY = 1U;   /* abaixo do SysTick (0) */

inline void enableTxIrq() {
    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
    LPUART1->CR1 |= USART_CR1_TXEIE_TXFNFIE;
    __set_PRIMASK(primask);
}

} // namespace

void init() {
    /* clocks: GPIOA e LPUART1 (fonte padrão do LPUART1 = PCLK1) */
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB1ENR2 |= RCC_APB1ENR2_LPUART1EN;
    (void)RCC->APB1ENR2;

    /* PA2 (TX) e PA3 (RX): função alternativa 12, alta velocidade,
     * pull-up no RX */
    GPIOA->MODER   = (GPIOA->MODER & ~(0xFU << 4)) | (0xAU << 4);
    GPIOA->AFR[0]  = (GPIOA->AFR[0] & ~(0xFFU << 8)) | (0xCCU << 8);
    GPIOA->OSPEEDR |= (0xFU << 4);
    GPIOA->PUPDR   = (GPIOA->PUPDR & ~(0xFU << 4)) | (0x1U << 6);

    /* LPUART: BRR = 256 * fck / baud (fck = PCLK1 = 170 MHz) */
    LPUART1->CR1 = 0U;
    LPUART1->BRR = static_cast<uint32_t>(
        (256ULL * bsp::SYSCLK_HZ) / BAUDRATE);
    LPUART1->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE;
    LPUART1->CR1 |= USART_CR1_UE;

    NVIC_SetPriority(LPUART1_IRQn, LPUART_IRQ_PRIORITY);
    NVIC_EnableIRQ(LPUART1_IRQn);
}

} // namespace sysview_uart

/* Chamada pelo SystemView a cada evento gravado: liga a interrupção de
 * TX vazio para drenar o buffer. Pode ser chamada de qualquer contexto. */
extern "C" void SEGGER_SYSVIEW_X_OnEventRecorded(unsigned NumBytes) {
    (void)NumBytes;
    sysview_uart::enableTxIrq();
}

extern "C" void LPUART1_IRQHandler(void) {
    using sysview_uart::stats;
    uint32_t const isr = LPUART1->ISR;

    if ((isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE | USART_ISR_PE)) != 0U) {
        LPUART1->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
        stats.rxErrors = stats.rxErrors + 1U;
    }

    if ((isr & USART_ISR_RXNE_RXFNE) != 0U) {
        /* Comandos estendidos do host (>= 128, ex.: GET_MODULE) têm um byte
         * de parâmetro. O SystemView lê comando+parâmetro de uma vez do
         * buffer de descida; se o comando fosse entregue sozinho, um evento
         * gravado antes do parâmetro chegar o processaria incompleto.
         * Por isso o par é retido e entregue atomicamente. */
        static bool pendingExt = false;
        static U8 extCmd = 0U;
        U8 const byte = static_cast<U8>(LPUART1->RDR);
        stats.rxBytes = stats.rxBytes + 1U;

        U8 msg[2];
        unsigned len = 0U;
        if (pendingExt) {
            msg[0] = extCmd;
            msg[1] = byte;
            len = 2U;
            pendingExt = false;
        } else if (byte >= 128U) {
            extCmd = byte;
            pendingExt = true;
        } else {
            msg[0] = byte;
            len = 1U;
        }
        if (len > 0U) {
            uint32_t const pm = __get_PRIMASK();
            __disable_irq();
            (void)SYSVIEW_REC_ProcessIncoming(msg, len);
            __set_PRIMASK(pm);
            (void)SEGGER_SYSVIEW_IsStarted();   /* processa START/STOP/... */
            sysview_uart::enableTxIrq();        /* resposta ou dados a enviar */
        }
    }

    /* TX: um byte por interrupção. A decisão de desligar a interrupção é
     * atômica em relação a SEGGER_SYSVIEW_X_OnEventRecorded() (que pode
     * vir do SysTick, de prioridade maior), para não perder a "partida". */
    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
    if (((LPUART1->CR1 & USART_CR1_TXEIE_TXFNFIE) != 0U)
        && ((LPUART1->ISR & USART_ISR_TXE_TXFNF) != 0U)) {
        U8 byte;
        if (SYSVIEW_REC_GetOutgoing(&byte, 1U) > 0) {
            LPUART1->TDR = byte;
            stats.txBytes = stats.txBytes + 1U;
        } else {
            LPUART1->CR1 &= ~USART_CR1_TXEIE_TXFNFIE;
        }
    }
    __set_PRIMASK(primask);
}

#endif /* MIROS_TRACE */
