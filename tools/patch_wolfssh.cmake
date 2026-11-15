# Patch the RSA SHA-2 algorithm list in the pinned wolfSSH 1.4.20
# managed component. The upstream literal ends with a comma outside the
# string, so rsa-sha2-512 is advertised without a valid algorithm name.
#
# The operation is idempotent and runs during CMake configure, after
# project() has fetched managed_components/.
cmake_minimum_required(VERSION 3.16)

get_filename_component(_mp_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_mp_internal "${_mp_root}/managed_components/wolfssl__wolfssh/src/internal.c")

if(NOT EXISTS "${_mp_internal}")
    message(FATAL_ERROR
        "wolfSSH 1.4.20 source is missing; run 'idf.py reconfigure' first")
endif()

file(READ "${_mp_internal}" _mp_text)
set(_mp_bad [=[    "rsa-sha2-512",]=])
set(_mp_good [=[    "rsa-sha2-512,"]=])

string(FIND "${_mp_text}" "${_mp_bad}" _mp_bad_pos)
if(NOT _mp_bad_pos EQUAL -1)
    string(REPLACE "${_mp_bad}" "${_mp_good}" _mp_text "${_mp_text}")
    file(WRITE "${_mp_internal}" "${_mp_text}")
endif()

string(FIND "${_mp_text}" "${_mp_good}" _mp_good_pos)
if(_mp_good_pos EQUAL -1)
    message(FATAL_ERROR
        "wolfSSH rsa-sha2-512 patch anchor is missing; check the pinned "
        "wolfSSH version")
endif()

message(STATUS "wolfSSH rsa-sha2-512 patch OK")
