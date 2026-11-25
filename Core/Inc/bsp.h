/*
 * bsp.h — constantes e serviços da placa NUCLEO-G474RE
 */
#ifndef INC_BSP_H_
#define INC_BSP_H_

#include <cstdint>

namespace bsp {

/* Frequência do SYSCLK configurada por SystemClock_Config():
 * HSI 16 MHz / PLLM 4 * PLLN 85 / PLLR 2 = 170 MHz (HCLK = PCLK1 = PCLK2). */
inline constexpr uint32_t SYSCLK_HZ = 170000000U;

} // namespace bsp

#endif /* INC_BSP_H_ */
