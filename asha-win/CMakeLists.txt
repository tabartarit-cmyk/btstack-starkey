cmake_minimum_required(VERSION 3.16)
project(asha_win LANGUAGES C CXX)

# A compiler avec MinGW-w64 (GCC), pas avec Visual Studio :
# le code ASHA du Pico utilise des extensions GCC.
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# asha-win/ est place a la racine du depot BTstack.
set(BTSTACK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

# Bibliotheque de modeles embarques (utilisee par le code du Pico)
include(FetchContent)
FetchContent_Declare(etl
    GIT_REPOSITORY https://github.com/ETLCPP/etl.git
    GIT_TAG        20.38.17)
FetchContent_MakeAvailable(etl)

# ---- BTstack (BLE seulement) ------------------------------------------------
file(GLOB BT_CORE "${BTSTACK_ROOT}/src/*.c")
# Codecs audio optionnels (LC3 / SBC...) : inutiles ici, et LC3 demande une bibliotheque externe
list(FILTER BT_CORE EXCLUDE REGEX "btstack_lc3.*\\.c$")
file(GLOB BT_BLE  "${BTSTACK_ROOT}/src/ble/*.c")
list(REMOVE_ITEM BT_BLE "${BTSTACK_ROOT}/src/ble/le_device_db_memory.c")
file(GLOB BT_WIN  "${BTSTACK_ROOT}/platform/windows/*.c")
list(REMOVE_ITEM BT_WIN "${BTSTACK_ROOT}/platform/windows/btstack_uart_block_windows.c")
# --- hci.c patche : permet de forcer la taille des fragments ACL LE ---------
# Le firmware Realtek annonce des tampons de 27 octets seulement, ce qui oblige
# a decouper chaque paquet ASHA (165 octets) en 7 fragments. L'option
# --le-acl-len N de asha-win remplace cette taille (variable asha_le_acl_len_override).
file(READ "${BTSTACK_ROOT}/src/hci.c" HCI_C_ORIG)
string(REPLACE
    "hci_stack->le_acl_packets_total_num = packet[8];"
    "hci_stack->le_acl_packets_total_num = packet[8];\n            { extern uint16_t asha_le_acl_len_override; if (asha_le_acl_len_override) { hci_stack->le_data_packets_length = asha_le_acl_len_override; } }"
    HCI_C_PATCHED "${HCI_C_ORIG}")
if(NOT HCI_C_PATCHED MATCHES "asha_le_acl_len_override")
    message(FATAL_ERROR "Patch de hci.c impossible : motif introuvable (version de BTstack differente ?)")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/patched/hci.c" "${HCI_C_PATCHED}")
list(REMOVE_ITEM BT_CORE "${BTSTACK_ROOT}/src/hci.c")
list(APPEND BT_CORE "${CMAKE_BINARY_DIR}/patched/hci.c")

set(BT_3RD
    "${BTSTACK_ROOT}/chipset/realtek/btstack_chipset_realtek.c"
    "${BTSTACK_ROOT}/3rd-party/micro-ecc/uECC.c"
    "${BTSTACK_ROOT}/3rd-party/rijndael/rijndael.c")

set(ASHA_SOURCES
    src/hearing_aid.cpp
    src/gatt_server.cpp
    src/asha_audio.c
    lib/g722/g722_encode.cc
    win/asha_bt_win.cpp
    win/audio_win.cpp
    win/capture_wasapi.cpp
    win/comm_win.cpp
    win/led_win.cpp
    win/logger_win.cpp
    win/realtime_win.cpp
    win/main_win.cpp
    win/runtime_settings_win.cpp
    win/shim_impl.cpp
    win/sync_win.cpp
    win/usb_settings_win.cpp)

# Construit BTstack + l'application. "suffix" distingue les variantes ;
# les arguments suivants sont des definitions de compilation.
function(add_asha_variant suffix)
    add_library(btstack${suffix} STATIC ${BT_CORE} ${BT_BLE} ${BT_WIN} ${BT_3RD})
    target_include_directories(btstack${suffix} PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "${BTSTACK_ROOT}/src"
        "${BTSTACK_ROOT}/src/ble"
        "${BTSTACK_ROOT}/src/classic"
        "${BTSTACK_ROOT}/platform/embedded"
        "${BTSTACK_ROOT}/platform/posix"
        "${BTSTACK_ROOT}/platform/windows"
        "${BTSTACK_ROOT}/3rd-party/micro-ecc"
        "${BTSTACK_ROOT}/3rd-party/rijndael"
        "${BTSTACK_ROOT}/chipset/zephyr"
        "${BTSTACK_ROOT}/chipset/realtek")
    target_compile_options(btstack${suffix} PRIVATE -w)

    add_executable(asha-win${suffix} ${ASHA_SOURCES})
    target_include_directories(asha-win${suffix} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/shim"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib"
        "${CMAKE_CURRENT_SOURCE_DIR}/win")
    target_link_libraries(asha-win${suffix} PRIVATE btstack${suffix} etl::etl setupapi winusb winmm ole32)
    target_compile_options(asha-win${suffix} PRIVATE -Wall -Wno-unused-function)
    target_link_options(asha-win${suffix} PRIVATE -static -static-libgcc -static-libstdc++)
    if(ARGN)
        target_compile_definitions(btstack${suffix} PUBLIC ${ARGN})
        target_compile_definitions(asha-win${suffix} PRIVATE ${ARGN})
    endif()
endfunction()

# Comme le firmware Pico : scan LE etendu
add_asha_variant("")
# Diagnostic : scan LE classique (controleurs dont le scan etendu ne remonte rien)
add_asha_variant("-legacyscan" ASHA_NO_EXT_ADV)
