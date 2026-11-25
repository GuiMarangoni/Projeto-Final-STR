/*
 * app.h — seleção da aplicação de demonstração
 *
 * MIROS_APP (CMake: -DMIROS_APP=<n>) escolhe qual Core/App/app_phase<n>.cpp
 * é compilado:
 *   1 = Fase 1 (yield, semáforos, FPU)
 *   3 = Fase 3 (produtor/consumidor com buffer circular)  [padrão]
 * Cada app_phase<n>.cpp só gera código quando MIROS_APP == n, então o
 * projeto também compila pela CubeIDE (que compila todo o Core/).
 */
#ifndef INC_APP_H_
#define INC_APP_H_

#ifndef MIROS_APP
#define MIROS_APP 3
#endif

namespace app {

/* Cria os semáforos/threads da aplicação (chamada entre OS_init e OS_run). */
void start();

} // namespace app

#endif /* INC_APP_H_ */
