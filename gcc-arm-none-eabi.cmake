# Toolchain CMake para GNU Arm (arm-none-eabi), alvo Cortex-M4F (STM32G474).
# Procura o compilador no PATH; se não achar, usa ARM_TOOLCHAIN_DIR
# (padrão: toolchain do MSYS2 ucrt64).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT DEFINED ARM_TOOLCHAIN_DIR)
    set(ARM_TOOLCHAIN_DIR "C:/msys64/ucrt64/bin")
endif()

find_program(ARM_GCC arm-none-eabi-gcc HINTS "${ARM_TOOLCHAIN_DIR}" REQUIRED)
get_filename_component(_tc_dir "${ARM_GCC}" DIRECTORY)

# CMAKE_EXECUTABLE_SUFFIX ainda não está definido aqui (sistema "Generic"),
# por isso o sufixo do host é tratado manualmente.
if(CMAKE_HOST_WIN32)
    set(_exe ".exe")
else()
    set(_exe "")
endif()

set(CMAKE_C_COMPILER   "${_tc_dir}/arm-none-eabi-gcc${_exe}")
set(CMAKE_CXX_COMPILER "${_tc_dir}/arm-none-eabi-g++${_exe}")
set(CMAKE_ASM_COMPILER "${_tc_dir}/arm-none-eabi-gcc${_exe}")
set(CMAKE_OBJCOPY      "${_tc_dir}/arm-none-eabi-objcopy${_exe}" CACHE FILEPATH "")
set(CMAKE_SIZE         "${_tc_dir}/arm-none-eabi-size${_exe}" CACHE FILEPATH "")

# Sem sistema operacional: testa o compilador gerando biblioteca estática, não executável.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
