/*********************************************************************
*                   (c) SEGGER Microcontroller GmbH                  *
*                        The Embedded Experts                        *
*                           www.segger.com                           *
**********************************************************************
*                                                                    *
*         SEGGER SystemView  * Real-time application analysis        *
*              https://github.com/SEGGERMicro/SystemView             *
*                                                                    *
**********************************************************************

---------------------------END-OF-HEADER------------------------------

Purpose : SEGGER SystemView configuration file.
          Set defines which deviate from the defaults (see SEGGER_SYSVIEW_ConfDefaults.h) here.          

Additional information:
  Required defines which must be set are:
    SEGGER_SYSVIEW_GET_TIMESTAMP
    SEGGER_SYSVIEW_GET_INTERRUPT_ID
  For known compilers and cores, these might be set to good defaults
  in SEGGER_SYSVIEW_ConfDefaults.h.
  
  SystemView needs a (nestable) locking mechanism.
  If not defined, the RTT locking mechanism is used,
  which then needs to be properly configured.
*/

#ifndef SEGGER_SYSVIEW_CONF_H
#define SEGGER_SYSVIEW_CONF_H

/*********************************************************************
*
*       Defines, configurable
*
**********************************************************************
*/

/*********************************************************************
*
*       Define: SEGGER_SYSVIEW_SECTION
*
*  Description
*    Section to place the SystemView RTT Buffer into.
*  Default
*    undefined: Do not place into a specific section.
*  Notes
*    If SEGGER_RTT_SECTION is defined, the default changes to use
*    this section for the SystemView RTT Buffer, too.
*/
#if !(defined SEGGER_SYSVIEW_SECTION) && (defined SEGGER_RTT_BUFFER_SECTION)
  #define SEGGER_SYSVIEW_SECTION                  SEGGER_RTT_BUFFER_SECTION
#endif


/*********************************************************************
* MiROS (STM32G474 + LPUART1)                                        *
**********************************************************************
*/
/* Buffer de eventos em RAM drenado pela UART: grande o bastante para
 * absorver rajadas (troca de contexto + ISRs) sem descartar eventos. */
#define SEGGER_SYSVIEW_RTT_BUFFER_SIZE            (8192)

/* Timestamp em ciclos de CPU derivado do SysTick (funciona igual na placa
 * e no Renode, onde o DWT->CYCCNT tem outra frequência). */
#define SEGGER_SYSVIEW_GET_TIMESTAMP()            SEGGER_SYSVIEW_X_GetTimestamp()

/* A descrição do módulo "MiROS" (nomes dos 11 eventos de API, em
 * miros_trace_sysview.cpp) tem ~330 caracteres; com o padrão de 128 ela é
 * truncada e o SystemView mostra os eventos 5..10 como "Function #5xx".
 * O buffer de pacote é estático (SEGGER_SYSVIEW_USE_STATIC_BUFFER = 1),
 * então isso custa só RAM global, não pilha das threads. */
#define SEGGER_SYSVIEW_MAX_STRING_LEN             (384)

/* Avisa o transporte (UART) que há dados novos para enviar. */
#define SEGGER_SYSVIEW_ON_EVENT_RECORDED(NumBytes) SEGGER_SYSVIEW_X_OnEventRecorded(NumBytes)


#endif  // SEGGER_SYSVIEW_CONF_H

/*************************** End of file ****************************/
