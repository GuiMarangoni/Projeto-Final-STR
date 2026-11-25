# Build CMake equivalente à configuração "Debug" do STM32CubeIDE (.cproject).
# O .cproject continua válido; este arquivo apenas permite compilar fora da IDE.
cmake_minimum_required(VERSION 3.22)

project(str-miros-stm32 LANGUAGES C CXX ASM)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

set(CMAKE_C_STANDARD 11)          # .cproject: isoc11
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)        # .cproject: isocpp20
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Nome do ELF esperado por str-renode.resc e str-miros-stm32.launch
set(TARGET_NAME str-miros-stm32)

# ---- Flags de CPU (Cortex-M4F, FPU fpv4-sp-d16, ABI hard) ----
set(MCU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)

# ---- Fontes (mesmas pastas do .cproject: Core e Drivers) ----
file(GLOB APP_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/Core/Src/*.c
    ${CMAKE_SOURCE_DIR}/Core/Src/*.cpp
    ${CMAKE_SOURCE_DIR}/Core/App/*.cpp
    ${CMAKE_SOURCE_DIR}/Core/Startup/*.s
)

# Aplicação de demonstração (Core/App/app_phase<N>.cpp): 1, 3, 4, 5 ou 6 (teste PIP em cadeia)
set(MIROS_APP 5 CACHE STRING "Aplicação de demonstração (1, 3, 4, 5 ou 6)")

# Fase 5: recurso protegido por Mutex com PIP (1) ou semáforo binário (0)
set(MIROS_PIP 1 CACHE STRING "App 5: 1 = Mutex com herança de prioridade, 0 = semáforo binário")

# Política de tempo real: 1 = EDF (padrão), 0 = Rate Monotonic (comparação)
set(MIROS_SCHED_EDF 1 CACHE STRING "Escalonador de tempo real: 1 = EDF, 0 = RM")
file(GLOB HAL_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/*.c
)

# ---- Trace (Fase 2): SEGGER SystemView sobre LPUART1 ----
option(MIROS_TRACE "Instrumentação do kernel com SEGGER SystemView" ON)
set(SEGGER_DIR ${CMAKE_SOURCE_DIR}/ThirdParty/SEGGER)
set(TRACE_SOURCES "")
if(MIROS_TRACE)
    file(GLOB TRACE_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/Core/Trace/*.cpp)
    # O handshake com o host fica em Core/Trace/sysview_uart.cpp (aceita o
    # hello do gravador IP e reconexões); Sample/COMM/SEGGER_SYSVIEW_REC.c
    # não é mais compilado.
    set(SEGGER_SOURCES
        ${SEGGER_DIR}/SystemView/SYSVIEW/SEGGER_SYSVIEW.c
        ${SEGGER_DIR}/RTT/RTT/SEGGER_RTT.c
    )
    # código de terceiros: sem warnings próprios (não é editado)
    set_source_files_properties(${SEGGER_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
    list(APPEND TRACE_SOURCES ${SEGGER_SOURCES})
endif()

add_executable(${TARGET_NAME} ${APP_SOURCES} ${HAL_SOURCES} ${TRACE_SOURCES})
set_target_properties(${TARGET_NAME} PROPERTIES SUFFIX ".elf")

target_include_directories(${TARGET_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/Core/Inc
    ${CMAKE_SOURCE_DIR}/Core/Trace
    ${SEGGER_DIR}/SystemView/SYSVIEW
    ${SEGGER_DIR}/SystemView/SEGGER
    ${SEGGER_DIR}/SystemView/Sample/COMM
    ${SEGGER_DIR}/RTT/RTT
    ${CMAKE_SOURCE_DIR}/Drivers/STM32G4xx_HAL_Driver/Inc
    ${CMAKE_SOURCE_DIR}/Drivers/STM32G4xx_HAL_Driver/Inc/Legacy
    ${CMAKE_SOURCE_DIR}/Drivers/CMSIS/Device/ST/STM32G4xx/Include
    ${CMAKE_SOURCE_DIR}/Drivers/CMSIS/Include
)

# Preempção por tick no kernel: 1 = preemptivo, 0 = só cooperativo
set(MIROS_PREEMPTIVE 1 CACHE STRING "Preempção por tick no MiROS (1/0)")

target_compile_definitions(${TARGET_NAME} PRIVATE
    USE_HAL_DRIVER
    STM32G474xx
    MIROS_PREEMPTIVE=${MIROS_PREEMPTIVE}
    MIROS_TRACE=$<BOOL:${MIROS_TRACE}>
    MIROS_APP=${MIROS_APP}
    MIROS_SCHED_EDF=${MIROS_SCHED_EDF}
    MIROS_PIP=${MIROS_PIP}
    $<$<CONFIG:Debug>:DEBUG>
)

target_compile_options(${TARGET_NAME} PRIVATE
    ${MCU_FLAGS}
    -ffunction-sections -fdata-sections
    -Wall
    -fstack-usage
    $<$<CONFIG:Debug>:-O0 -g3>
    $<$<CONFIG:Release>:-Os>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-use-cxa-atexit>
    $<$<COMPILE_LANGUAGE:ASM>:-x assembler-with-cpp>
    --specs=nano.specs
)

target_link_options(${TARGET_NAME} PRIVATE
    ${MCU_FLAGS}
    -T${CMAKE_SOURCE_DIR}/STM32G474RETX_FLASH.ld
    --specs=nosys.specs
    --specs=nano.specs
    -static
    -Wl,-Map=${TARGET_NAME}.map
    -Wl,--gc-sections
    -Wl,--print-memory-usage
)

target_link_libraries(${TARGET_NAME} PRIVATE
    -Wl,--start-group c m stdc++ supc++ -Wl,--end-group
)

set_property(TARGET ${TARGET_NAME} APPEND PROPERTY
    LINK_DEPENDS ${CMAKE_SOURCE_DIR}/STM32G474RETX_FLASH.ld)

# ---- Pós-build: .hex, .bin e tamanho ----
add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:${TARGET_NAME}> ${TARGET_NAME}.hex
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${TARGET_NAME}> ${TARGET_NAME}.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${TARGET_NAME}>
    COMMENT "Gerando ${TARGET_NAME}.hex/.bin"
)
