cmake_minimum_required(VERSION 3.20)

project(switch2con VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(SWITCH2CON_BUILD_SHARED "Also build switch2con.dll shared library" OFF)
option(SWITCH2CON_BUILD_TESTS "Build automated unit and integration tests" ON)

if (MSVC)
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

include(cmake/FetchDependencies.cmake)

# ---------------------------------------------------------------------------
# 1. btstack_winusb (STATIC)
# ---------------------------------------------------------------------------
file(GLOB _BTSTACK_SRC_CORE "${SWITCH2CON_BTSTACK_ROOT}/src/*.c")
file(GLOB _BTSTACK_SRC_BLE "${SWITCH2CON_BTSTACK_ROOT}/src/ble/*.c")
list(REMOVE_ITEM _BTSTACK_SRC_CORE
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_audio.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_audio_generator.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_audio_player.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_audio_song.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_lc3.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_lc3_google.c"
  "${SWITCH2CON_BTSTACK_ROOT}/src/btstack_lc3plus_fraunhofer.c"
)
list(REMOVE_ITEM _BTSTACK_SRC_BLE "${SWITCH2CON_BTSTACK_ROOT}/src/ble/le_device_db_memory.c")

set(_BTSTACK_SOURCES
  ${_BTSTACK_SRC_CORE}
  ${_BTSTACK_SRC_BLE}
  ${SWITCH2CON_BTSTACK_ROOT}/3rd-party/micro-ecc/uECC.c
  ${SWITCH2CON_BTSTACK_ROOT}/3rd-party/rijndael/rijndael.c
  ${SWITCH2CON_BTSTACK_ROOT}/chipset/realtek/btstack_chipset_realtek.c
  ${SWITCH2CON_BTSTACK_ROOT}/platform/windows/btstack_run_loop_windows.c
  ${SWITCH2CON_BTSTACK_ROOT}/platform/windows/btstack_tlv_windows.c
  ${SWITCH2CON_BTSTACK_ROOT}/platform/windows/hci_transport_h2_winusb.c
)

add_library(btstack_winusb STATIC ${_BTSTACK_SOURCES})
target_include_directories(btstack_winusb
  PUBLIC
    src/core
    ${SWITCH2CON_BTSTACK_ROOT}/src
    ${SWITCH2CON_BTSTACK_ROOT}/chipset/realtek
    ${SWITCH2CON_BTSTACK_ROOT}/chipset/zephyr
    ${SWITCH2CON_BTSTACK_ROOT}/platform/windows
    ${SWITCH2CON_BTSTACK_ROOT}/3rd-party/micro-ecc
    ${SWITCH2CON_BTSTACK_ROOT}/3rd-party/rijndael
)
target_compile_definitions(btstack_winusb PUBLIC HAVE_POSIX_FILE_IO)

# ---------------------------------------------------------------------------
# 2. switch2con_protocol (STATIC - BTstack-free protocol, report, input lease)
# ---------------------------------------------------------------------------
add_library(switch2con_protocol STATIC
  src/core/controller_input.cpp
  src/core/ns2_pro2_codec.cpp
  src/core/ns2_pro2_report.cpp
  src/core/input_lease.cpp
)
target_include_directories(switch2con_protocol
  PUBLIC
    include
    src/core
)
target_link_libraries(switch2con_protocol
  PUBLIC
    nlohmann_json::nlohmann_json
    bcrypt
)

# ---------------------------------------------------------------------------
# 3. switch2con_core (STATIC - Full BTstack WinUSB runtime + C ABI)
# ---------------------------------------------------------------------------
add_library(switch2con_core STATIC
  src/core/btstack_ns2_runtime.cpp
  src/core/switch2con_c_api.cpp
)
target_include_directories(switch2con_core
  PUBLIC
    include
    src/core
)
target_link_libraries(switch2con_core
  PUBLIC
    switch2con_protocol
  PRIVATE
    btstack_winusb
    setupapi
    winusb
)
target_compile_definitions(switch2con_core PRIVATE SWITCH2CON_HAS_BTSTACK=1)

if (SWITCH2CON_BUILD_SHARED)
  add_library(switch2con_shared SHARED
    src/core/btstack_ns2_runtime.cpp
    src/core/switch2con_c_api.cpp
  )
  set_target_properties(switch2con_shared PROPERTIES
    OUTPUT_NAME switch2con
    PDB_NAME switch2con_shared
  )
  target_include_directories(switch2con_shared PUBLIC include PRIVATE src/core)
  target_link_libraries(switch2con_shared
    PRIVATE
      switch2con_protocol
      btstack_winusb
      setupapi
      winusb
  )
  target_compile_definitions(switch2con_shared
    PUBLIC S2C_SHARED
    PRIVATE S2C_EXPORTS SWITCH2CON_HAS_BTSTACK=1
  )
endif()

# ---------------------------------------------------------------------------
# 4. switch2con_server (STATIC - HTTP REST + WebSocket hub over ISession)
# ---------------------------------------------------------------------------
set(_GUI_HTML_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/server/gui/index.html")
set(_GUI_ASSETS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/gui_assets.h")
add_custom_command(
  OUTPUT "${_GUI_ASSETS_HEADER}"
  COMMAND ${CMAKE_COMMAND}
    "-DINPUT_FILE=${_GUI_HTML_INPUT}"
    "-DOUTPUT_FILE=${_GUI_ASSETS_HEADER}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedGuiAsset.cmake"
  DEPENDS
    "${_GUI_HTML_INPUT}"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedGuiAsset.cmake"
  COMMENT "Embedding Web GUI asset into gui_assets.h"
  VERBATIM
)

add_library(switch2con_server STATIC
  src/server/ws_hub.cpp
  src/server/routes.cpp
  src/server/server.cpp
  "${_GUI_ASSETS_HEADER}"
)
target_include_directories(switch2con_server
  PUBLIC
    src/server
    src/core
    include
  PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(switch2con_server
  PUBLIC
    switch2con_protocol
    Crow::Crow
    asio::asio
    nlohmann_json::nlohmann_json
)
target_compile_definitions(switch2con_server PRIVATE SWITCH2CON_VERSION="${PROJECT_VERSION}")

# ---------------------------------------------------------------------------
# 5. switch2con (EXECUTABLE - Resident daemon + auxiliary CLI)
# ---------------------------------------------------------------------------
add_executable(switch2con
  src/cli/http_ws_client.cpp
  src/cli/commands.cpp
  src/cli/main.cpp
)
target_include_directories(switch2con PRIVATE src/cli src/server src/core include)
target_link_libraries(switch2con
  PRIVATE
    switch2con_server
    switch2con_core
    winhttp
    shell32
)
target_compile_definitions(switch2con PRIVATE SWITCH2CON_VERSION="${PROJECT_VERSION}")

# ---------------------------------------------------------------------------
# 6. Automated Tests (hardware-free)
# ---------------------------------------------------------------------------
if (SWITCH2CON_BUILD_TESTS)
  enable_testing()

  add_executable(test_ns2_pro2_codec tests/test_ns2_pro2_codec.cpp)
  target_link_libraries(test_ns2_pro2_codec PRIVATE switch2con_protocol)
  add_test(NAME test_ns2_pro2_codec COMMAND test_ns2_pro2_codec)

  add_executable(test_ns2_pro2_report tests/test_ns2_pro2_report.cpp)
  target_link_libraries(test_ns2_pro2_report PRIVATE switch2con_protocol)
  add_test(NAME test_ns2_pro2_report COMMAND test_ns2_pro2_report)

  add_executable(test_input_lease tests/test_input_lease.cpp)
  target_link_libraries(test_input_lease PRIVATE switch2con_protocol)
  add_test(NAME test_input_lease COMMAND test_input_lease)

  add_executable(test_server_api
    tests/test_server_api.cpp
    src/cli/http_ws_client.cpp
  )
  target_include_directories(test_server_api PRIVATE tests src/cli src/server src/core include)
  target_link_libraries(test_server_api PRIVATE switch2con_server winhttp)
  add_test(NAME test_server_api COMMAND test_server_api)
endif()
