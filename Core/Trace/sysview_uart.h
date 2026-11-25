/*
 * sysview_uart.h — transporte do SEGGER SystemView pela LPUART1
 * (PA2 = TX, PA3 = RX: porta COM virtual do ST-LINK na NUCLEO-G474RE).
 */
#ifndef CORE_TRACE_SYSVIEW_UART_H_
#define CORE_TRACE_SYSVIEW_UART_H_

#include <cstdint>

namespace sysview_uart {

inline constexpr uint32_t BAUDRATE = 921600U;

/* Configura GPIO, LPUART1 (8N1) e a interrupção. */
void init();

/* Estatísticas (lidas pelo teste/GDB) */
struct Stats {
    uint32_t txBytes;
    uint32_t rxBytes;
    uint32_t rxErrors;
};
extern volatile Stats stats;

} // namespace sysview_uart

#endif /* CORE_TRACE_SYSVIEW_UART_H_ */
