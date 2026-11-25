/*
 * miros_port.h — camada de portabilidade do kernel (ARM Cortex-M4F)
 *
 * Tudo o que depende da arquitetura fica aqui e em miros_port_cm4f.cpp:
 * seção crítica, disparo da troca de contexto e formato do frame inicial.
 * O kernel (miros.cpp) só usa estas funções.
 */

#ifndef INC_MIROS_PORT_H_
#define INC_MIROS_PORT_H_

#include <cstdint>
#include "miros.h"
#include "stm32g4xx.h"   /* CMSIS: __get_PRIMASK, SCB, ... */

namespace rtos::port {

/* Seção crítica aninhável (RAII): salva o PRIMASK, desabilita interrupções
 * e restaura o estado anterior na destruição. */
class CriticalSection {
public:
    CriticalSection() : primask_(__get_PRIMASK()) { __disable_irq(); }
    ~CriticalSection() { __set_PRIMASK(primask_); }
    CriticalSection(CriticalSection const &) = delete;
    CriticalSection &operator=(CriticalSection const &) = delete;
private:
    uint32_t primask_;
};

/* Solicita a troca de contexto: pende o PendSV (prioridade mínima), que
 * executa assim que nenhuma outra exceção/seção crítica estiver ativa. */
inline void requestContextSwitch() {
    SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
}

/* true se estiver executando em modo handler (ISR). */
inline bool inIsr() {
    return (__get_IPSR() != 0U);
}

/* true se as interrupções estiverem habilitadas (PRIMASK = 0). Chamadas
 * bloqueantes exigem isso: a troca de contexto só ocorre quando o PendSV
 * pendente pode ser atendido. */
inline bool irqEnabled() {
    return (__get_PRIMASK() == 0U);
}

/* Configura prioridades das exceções do kernel (PendSV = mínima). */
void init();

/* Monta o frame inicial de uma thread no topo da pilha e devolve o
 * stack pointer a ser salvo no TCB. */
uint32_t *initStackFrame(uint32_t *stackTop, ThreadHandler handler);

} // namespace rtos::port

#endif /* INC_MIROS_PORT_H_ */
