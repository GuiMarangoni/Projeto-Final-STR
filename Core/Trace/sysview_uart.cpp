/*
 * sysview_uart.cpp — transporte do SEGGER SystemView pela LPUART1
 *
 * Handshake: o host envia um "hello" e o alvo responde com o seu; depois o
 * alvo envia o conteúdo do buffer RTT do SystemView e os comandos do host
 * (START, STOP, ...) chegam pelo RX e vão ao buffer de descida, processado
 * por SEGGER_SYSVIEW_IsStarted(). Dois formatos de hello são aceitos:
 *   - curto  (gravador UART do SystemView): "SV" + 2 bytes de versão;
 *   - longo  (gravador IP, usado com o Renode, que expõe a LPUART1 numa
 *     porta TCP — ver str-renode.resc): 32 bytes, "SEGGER SystemView Vx.yy.zz"
 *     completado com zeros. A resposta usa o mesmo formato do pedido.
 *
 * Esta máquina de estados substitui a SEGGER_SYSVIEW_REC.c, que só aceita o
 * hello curto e uma única conexão por boot. Aqui um novo hello é aceito a
 * qualquer momento (reconexão do SystemView sem reiniciar o alvo): o trace
 * em andamento é parado e os dados antigos são descartados, para que o
 * START do novo host gere de novo os pacotes de inicialização. O byte 'S'
 * nunca é um comando válido do SystemView (1..7, 127, >= 128), então pode
 * marcar o início de um hello mesmo durante a gravação.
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
#include "SEGGER_RTT.h"

namespace sysview_uart {

volatile Stats stats = {0U, 0U, 0U};

namespace {

constexpr uint32_t LPUART_IRQ_PRIORITY = 1U;   /* abaixo do SysTick (0) */

/* ---- handshake (todo o estado abaixo só é usado na ISR da LPUART1) ---- */
constexpr unsigned HELLO_SHORT = 4U;
constexpr unsigned HELLO_LONG  = 32U;
constexpr char LONG_PREFIX[] = "SEGGER SystemView";   /* validado no pedido */
constexpr unsigned LONG_PREFIX_LEN = sizeof(LONG_PREFIX) - 1U;

/* Resposta curta: mesmos bytes que a SEGGER_SYSVIEW_REC.c enviava. */
constexpr U8 REPLY_SHORT[HELLO_SHORT] = {'S', 'V', 6U, 7U};
/* Resposta longa: "SEGGER SystemView V<maj>.<min>.<rev>" + zeros. */
constexpr U8 REPLY_LONG[HELLO_LONG] = {
    'S', 'E', 'G', 'G', 'E', 'R', ' ', 'S', 'y', 's', 't', 'e', 'm', 'V', 'i', 'e', 'w', ' ', 'V',
    static_cast<U8>('0' + SEGGER_SYSVIEW_MAJOR), '.',
    static_cast<U8>('0' + SEGGER_SYSVIEW_MINOR / 10), static_cast<U8>('0' + SEGGER_SYSVIEW_MINOR % 10), '.',
    static_cast<U8>('0' + SEGGER_SYSVIEW_REV / 10), static_cast<U8>('0' + SEGGER_SYSVIEW_REV % 10),
    0U, 0U, 0U, 0U, 0U, 0U};

bool recording = false;          /* false: esperando hello */
unsigned helloLen = 0U;          /* bytes do hello recebidos */
unsigned helloNeed = 0U;         /* tamanho esperado (4 ou 32) */
U8 const *reply = nullptr;       /* resposta pendente (enviada antes do RTT) */
unsigned replyLen = 0U;
unsigned replyPos = 0U;
int channel = -1;
bool pendingExt = false;         /* comando estendido esperando o parâmetro */
U8 extCmd = 0U;

/* Descarta o que estiver no buffer de subida (chamar com IRQs desabilitadas). */
void discardUpBuffer() {
    U8 junk[32];
    while (SEGGER_RTT_ReadUpBufferNoLock(channel, junk, sizeof(junk)) > 0U) {
    }
}

/* Hello completo: nova sessão. */
void startSession() {
    uint32_t const pm = __get_PRIMASK();
    __disable_irq();
    channel = SEGGER_SYSVIEW_GetChannelID();
    SEGGER_SYSVIEW_Stop();       /* sem efeito se não estava gravando */
    discardUpBuffer();           /* o que sobrou da sessão anterior */
    __set_PRIMASK(pm);
    reply = (helloNeed == HELLO_LONG) ? REPLY_LONG : REPLY_SHORT;
    replyLen = helloNeed;
    replyPos = 0U;
    pendingExt = false;
    recording = true;
}

/* Um byte do hello. Retorna sem efeito colateral se o byte não encaixa. */
void helloByte(U8 byte) {
    bool ok;
    if (helloLen == 0U) {
        ok = (byte == 'S');
    } else if (helloLen == 1U) {
        ok = (byte == 'V') || (byte == 'E');
        if (ok) {
            helloNeed = (byte == 'V') ? HELLO_SHORT : HELLO_LONG;
        }
    } else if ((helloNeed == HELLO_LONG) && (helloLen < LONG_PREFIX_LEN)) {
        ok = (byte == static_cast<U8>(LONG_PREFIX[helloLen]));
    } else {
        ok = true;               /* versão do host / preenchimento */
    }
    if (!ok) {                   /* recomeça; um 'S' pode iniciar outro hello */
        helloLen = (byte == 'S') ? 1U : 0U;
        return;
    }
    ++helloLen;
    if ((helloLen >= 2U) && (helloLen >= helloNeed)) {
        helloLen = 0U;
        startSession();
    }
}

/* Entrega um comando do host ao SystemView. */
void deliver(U8 const *msg, unsigned len) {
    uint32_t const pm = __get_PRIMASK();
    __disable_irq();
    (void)SEGGER_RTT_WriteDownBuffer(static_cast<unsigned>(channel), msg, len);
    __set_PRIMASK(pm);
    (void)SEGGER_SYSVIEW_IsStarted();   /* processa START/STOP/... */

    /* STOP encerra a sessão: o host costuma fechar a conexão logo depois, e
     * bytes enviados a partir daí ficariam retidos (no Renode, pelo socket)
     * e chegariam ao próximo host antes da resposta ao hello dele. Por isso
     * nada mais é transmitido até um novo hello. */
    if ((len == 1U) && (msg[0] == 2U)) {     /* SEGGER_SYSVIEW_COMMAND_ID_STOP */
        uint32_t const pm2 = __get_PRIMASK();
        __disable_irq();
        discardUpBuffer();
        recording = false;
        helloLen = 0U;
        __set_PRIMASK(pm2);
    }
}

void rxByte(U8 byte) {
    if (recording) {
        if (pendingExt) {
            /* Comandos estendidos (>= 128, ex.: GET_MODULE) têm um byte de
             * parâmetro. O SystemView lê comando+parâmetro de uma vez; se o
             * comando fosse entregue sozinho, um evento gravado antes do
             * parâmetro chegar o processaria incompleto. Por isso o par é
             * retido e entregue atomicamente. */
            U8 const msg[2] = {extCmd, byte};
            pendingExt = false;
            deliver(msg, 2U);
            return;
        }
        if (byte >= 128U) {
            extCmd = byte;
            pendingExt = true;
            return;
        }
        if (byte != 'S') {
            deliver(&byte, 1U);
            return;
        }
        recording = false;       /* 'S': início de um novo hello */
        helloLen = 0U;
    }
    helloByte(byte);
}

/* Próximo byte a transmitir: resposta do hello, depois o buffer RTT. */
bool txByte(U8 &out) {
    if (replyPos < replyLen) {
        out = reply[replyPos];
        ++replyPos;
        return true;
    }
    if (!recording) {
        return false;
    }
    return SEGGER_RTT_ReadUpBufferNoLock(channel, &out, 1U) > 0U;
}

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
        U8 const byte = static_cast<U8>(LPUART1->RDR);
        stats.rxBytes = stats.rxBytes + 1U;
        sysview_uart::rxByte(byte);
        sysview_uart::enableTxIrq();            /* resposta ou dados a enviar */
    }

    /* TX: um byte por interrupção. A decisão de desligar a interrupção é
     * atômica em relação a SEGGER_SYSVIEW_X_OnEventRecorded() (que pode
     * vir do SysTick, de prioridade maior), para não perder a "partida". */
    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
    if (((LPUART1->CR1 & USART_CR1_TXEIE_TXFNFIE) != 0U)
        && ((LPUART1->ISR & USART_ISR_TXE_TXFNF) != 0U)) {
        U8 byte;
        if (sysview_uart::txByte(byte)) {
            LPUART1->TDR = byte;
            stats.txBytes = stats.txBytes + 1U;
        } else {
            LPUART1->CR1 &= ~USART_CR1_TXEIE_TXFNFIE;
        }
    }
    __set_PRIMASK(primask);
}

#endif /* MIROS_TRACE */
