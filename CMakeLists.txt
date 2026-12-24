# MicroPot-C5 — ESP32-C5 resource-constrained multi-virtual-device honeypot
# Multi-virtual-device ESP32-C5 honeypot with unified management and JSONL events.
cmake_minimum_required(VERSION 3.16)

# Brand behaviour modules live under components/brands/ so they stay grouped.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/components/brands"
    "${CMAKE_CURRENT_LIST_DIR}/components/wolfssl")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(micropot_c5)

# wolfSSH remains a managed component; patch its 1.4.20 algorithm list
# after project() fetches managed_components and before compilation.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -P
            "${CMAKE_CURRENT_LIST_DIR}/tools/patch_wolfssh.cmake"
    RESULT_VARIABLE mp_wolfssh_patch_rc
    OUTPUT_VARIABLE mp_wolfssh_patch_out
    ERROR_VARIABLE  mp_wolfssh_patch_err
)
if(NOT mp_wolfssh_patch_rc EQUAL 0)
    message(FATAL_ERROR
        "wolfSSH compatibility patch failed (exit ${mp_wolfssh_patch_rc}):\n"
        "${mp_wolfssh_patch_out}${mp_wolfssh_patch_err}")
endif()
message(STATUS "${mp_wolfssh_patch_out}")

# WOLFSSL_WOLFSSH exposes wc_SSH_KDF(), which wolfSSH's KEX needs.
if(TARGET __idf_wolfssl)
    target_compile_options(__idf_wolfssl PRIVATE -Wno-error=cpp)
    target_compile_definitions(__idf_wolfssl PRIVATE WOLFSSL_WOLFSSH)
endif()

# Alias vdev demux: our LWIP_HOOK_IP4_INPUT lives in mp_core's
# mp_lwip_hooks.h, injected into the lwip build via the IDF extension point.
if(TARGET __idf_lwip)
    # target_compile_definitions handles per-generator quoting; passing a
    # raw -D...=\"...\" through target_compile_options is fragile on the
    # Windows Ninja/cmd path.
    target_compile_definitions(__idf_lwip PRIVATE
        "-DESP_IDF_LWIP_HOOK_FILENAME=\"mp_lwip_hooks.h\"")
    target_include_directories(__idf_lwip PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/components/mp_core/include")
endif()
if(TARGET __idf_wolfssl__wolfssh)
    target_compile_options(__idf_wolfssl__wolfssh PRIVATE -Wno-error=cpp)
    target_compile_definitions(__idf_wolfssl__wolfssh PRIVATE
        WOLFSSL_WOLFSSH WOLFSSH_YES_RSA_SHA2_512)
endif()
