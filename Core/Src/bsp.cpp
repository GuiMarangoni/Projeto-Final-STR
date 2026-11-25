/*
 * bsp.cpp — Board Support Package: NUCLEO-G474RE (STM32G474RE)
 *
 * Callbacks do kernel dependentes da placa: clock do sistema, temporizador
 * do tick (SysTick), idle e tratamento de asserções.
 */
#include <cstdint>
#include "main.h"
#include "miros.h"
#include "qassert.h"

namespace {

/* Frequência do SYSCLK configurada por SystemClock_Config():
 * HSI 16 MHz / PLLM 4 * PLLN 85 / PLLR 2 = 170 MHz.
 * Usada para programar o SysTick em vez de SystemCoreClockUpdate(), que
 * no Renode lê um RCC apenas simulado (stub) e calcula um valor incorreto. */
constexpr uint32_t SYSCLK_HZ = 170000000U;

void SystemClock_Config() {
    RCC_OscInitTypeDef RCC_OscInitStruct = {};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {};

    /* Habilita o clock do PWR antes de acessar seus registradores
     * (HAL_Init()/HAL_MspInit() não são chamados neste projeto). */
    __HAL_RCC_PWR_CLK_ENABLE();

    /** Configure the main internal regulator output voltage */
    HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);

    /** Initializes the RCC Oscillators according to the specified parameters
     * in the RCC_OscInitTypeDef structure. */
    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    RCC_OscInitStruct.HSIState = RCC_HSI_ON;
    RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    RCC_OscInitStruct.PLL.PLLM = RCC_PLLM_DIV4;
    RCC_OscInitStruct.PLL.PLLN = 85;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
    RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
    RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
    (void)HAL_RCC_OscConfig(&RCC_OscInitStruct);

    /** Initializes the CPU, AHB and APB buses clocks */
    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
    /* No Renode a latência da flash não é emulada e esta chamada retorna
     * erro; na placa ela deve retornar HAL_OK. */
    (void)HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4);
}

} // namespace

namespace rtos {

void OS_onStartup() {
    SystemClock_Config();
    SystemCoreClock = SYSCLK_HZ; /* valor fixo; ver comentário em SYSCLK_HZ */
    SysTick_Config(SystemCoreClock / TICKS_PER_SEC);

    /* SysTick com a prioridade mais alta */
    NVIC_SetPriority(SysTick_IRQn, 0U);
}

void OS_onIdle() {
#ifdef NDEBUG
    __WFI(); /* para a CPU até a próxima interrupção */
#endif
}

} // namespace rtos

/* Informações da última asserção que falhou (inspecionáveis pelo GDB). */
extern "C" {
char const * volatile Q_assertModule = nullptr;
volatile int Q_assertLine = 0;
}

void Q_onAssert(char const * const module, int const loc) {
    __disable_irq();
    Q_assertModule = module;
    Q_assertLine = loc;
#ifdef NDEBUG
    NVIC_SystemReset();
#else
    for (;;) {   /* Debug: para aqui para inspeção (ponto de breakpoint) */
    }
#endif
}
