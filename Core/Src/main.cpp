/*
 * main.cpp — ponto de entrada: inicializa o kernel, cria as threads da
 * aplicação selecionada (MIROS_APP, ver app.h) e transfere o controle ao
 * escalonador.
 */
#include <array>
#include <cstdint>
#include "app.h"
#include "miros.h"

namespace {
std::array<uint32_t, 128> idleStack;
}

int main() {
    rtos::OS_init(idleStack);
    app::start();
    rtos::OS_run();   /* não retorna */
}
