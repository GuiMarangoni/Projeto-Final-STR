/*********************************************************************
*                   (c) SEGGER Microcontroller GmbH                  *
*                        The Embedded Experts                        *
*                           www.segger.com                           *
**********************************************************************
*                                                                    *
*        SEGGER RTT * Real Time Transfer for embedded targets        *
*                  https://github.com/SEGGERMicro/RTT                *
*                                                                    *
**********************************************************************

---------------------------END-OF-HEADER------------------------------
Purpose : User configuration file for RTT.
          For available configuration,
          refer to SEGGER_RTT_ConfDefaults.h.

----------------------------------------------------------------------
*/

#ifndef SEGGER_RTT_CONF_H
#define SEGGER_RTT_CONF_H


/*********************************************************************
*
*       Defines, configurable
*
**********************************************************************
*/
/* MiROS: o RTT é usado apenas como buffer em RAM do SystemView; os dados
 * saem pela LPUART1 (Core/Trace/sysview_uart.cpp), não por J-Link. */
#define SEGGER_RTT_MAX_NUM_UP_BUFFERS     (2)
#define SEGGER_RTT_MAX_NUM_DOWN_BUFFERS   (2)
#define BUFFER_SIZE_UP                    (64)   /* canal 0 (terminal, não usado) */
#define BUFFER_SIZE_DOWN                  (16)
#define RTT_USE_ASM                       (0)    /* sem SEGGER_RTT_ASM_ARMv7M.S */

/* Lock por PRIMASK (desabilita todas as interrupções). O padrão usa
 * BASEPRI = 0x20, que NÃO mascara o SysTick (prioridade 0) — eventos
 * gravados no SysTick poderiam corromper um registro em andamento. */
#define SEGGER_RTT_LOCK()   {                                              \
            unsigned int _SEGGER_RTT__LockState;                           \
            __asm volatile ("mrs   %0, primask  \n\t"                      \
                            "cpsid i            \n\t"                      \
                            : "=r" (_SEGGER_RTT__LockState) : : "memory");

#define SEGGER_RTT_UNLOCK()                                                \
            __asm volatile ("msr   primask, %0  \n\t"                      \
                            : : "r" (_SEGGER_RTT__LockState) : "memory");  \
        }

#endif
/*************************** End of file ****************************/
