# Build wolfSSL from the pinned submodule through its ESP-IDF adapter.
get_filename_component(WOLFSSL_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/wolfssl" ABSOLUTE)
set(CONFIG_CUSTOM_SETTING_WOLFSSL_ROOT "${WOLFSSL_ROOT}")

if(NOT EXISTS "${WOLFSSL_ROOT}/wolfcrypt/src/random.c")
    message(FATAL_ERROR
        "wolfSSL submodule is missing; run: "
        "git submodule update --init --recursive")
endif()

set(mp_wolfssl_adapter
    "${WOLFSSL_ROOT}/IDE/Espressif/ESP-IDF/examples/template/components/wolfssl/CMakeLists.txt")
if(NOT EXISTS "${mp_wolfssl_adapter}")
    message(FATAL_ERROR
        "wolfSSL ESP-IDF component adapter is missing: ${mp_wolfssl_adapter}")
endif()
include("${mp_wolfssl_adapter}")
unset(mp_wolfssl_adapter)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    # Every wolfSSL consumer must see the project-owned feature configuration.
    target_include_directories(${COMPONENT_LIB} BEFORE PUBLIC
        "${CMAKE_CURRENT_LIST_DIR}/include")

    # ESP-IDF 6.1 compiles C as gnu23, where thread_local is a keyword, but
    # the upstream memory diagnostics file uses it as an identifier.
    set_source_files_properties(
        "${WOLFSSL_ROOT}/wolfcrypt/src/port/Espressif/esp_sdk_mem_lib.c"
        PROPERTIES COMPILE_OPTIONS "-std=gnu17")
endif()
