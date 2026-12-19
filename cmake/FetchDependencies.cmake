include(FetchContent)

# Allow older cmake_minimum_required() declarations in fetched third-party projects
# when building with CMake 4.x.
set(CMAKE_POLICY_VERSION_MINIMUM "3.5" CACHE STRING "" FORCE)

# 1. bluekitchen/btstack
set(SWITCH2CON_BTSTACK_ROOT "" CACHE PATH "Optional path to an existing bluekitchen/btstack checkout")
if (SWITCH2CON_BTSTACK_ROOT AND NOT EXISTS "${SWITCH2CON_BTSTACK_ROOT}/3rd-party/md5/md5.c")
  message(WARNING "Ignoring incomplete SWITCH2CON_BTSTACK_ROOT: ${SWITCH2CON_BTSTACK_ROOT}")
  set(SWITCH2CON_BTSTACK_ROOT "" CACHE PATH "" FORCE)
endif()

set(_btstack_fetched FALSE)
if (NOT SWITCH2CON_BTSTACK_ROOT)
  FetchContent_Declare(
    btstack
    GIT_REPOSITORY https://github.com/bluekitchen/btstack.git
    GIT_TAG        330e195362752c93fde6b1d2a2310c8128d95369
  )
  FetchContent_MakeAvailable(btstack)
  set(SWITCH2CON_BTSTACK_ROOT "${btstack_SOURCE_DIR}")
  set(_btstack_fetched TRUE)
endif()

# Patch upstream WinUSB control transfer length bug (only on FetchContent checkout; warn on user-supplied tree).
set(_btstack_winusb_c "${SWITCH2CON_BTSTACK_ROOT}/platform/windows/hci_transport_h2_winusb.c")
if (EXISTS "${_btstack_winusb_c}")
  file(READ "${_btstack_winusb_c}" _winusb_orig)
  string(REPLACE
    "setup_packet.Length = sizeof(size);"
    "setup_packet.Length = (USHORT) size;"
    _winusb_patched
    "${_winusb_orig}")
  if (NOT _winusb_orig STREQUAL _winusb_patched)
    if (_btstack_fetched)
      file(WRITE "${_btstack_winusb_c}" "${_winusb_patched}")
    else()
      message(WARNING "External SWITCH2CON_BTSTACK_ROOT (${_btstack_winusb_c}) still has 'setup_packet.Length = sizeof(size);'. Patch it to '(USHORT) size;' to avoid WinUSB firmware upload bugs.")
    endif()
  endif()
endif()

# Patch BTstack LE ACL fragmentation so Realtek controllers (0x005d) reporting legacy 27-byte
# LE Read Buffer Size can send unfragmented ACL packets up to negotiated DLE max_tx_octets
# (within the controller's BR/EDR/shared acl_data_packet_length).
set(_btstack_hci_c "${SWITCH2CON_BTSTACK_ROOT}/src/hci.c")
if (EXISTS "${_btstack_hci_c}")
  file(READ "${_btstack_hci_c}" _hci_orig)
  set(_hci_frag_old "#ifdef ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS
    if (hci_is_le_connection(connection) && (connection->le_max_tx_octets < max_acl_data_packet_length)){
        max_acl_data_packet_length = connection->le_max_tx_octets;
    }
#endif")
  set(_hci_frag_new "#ifdef ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS
    if (hci_is_le_connection(connection)){
        if (hci_stack->manufacturer == 0x005du
            && hci_stack->le_data_packets_length == 27u
            && connection->le_max_tx_octets > max_acl_data_packet_length
            && connection->le_max_tx_octets <= hci_stack->acl_data_packet_length) {
            max_acl_data_packet_length = connection->le_max_tx_octets;
        } else if (connection->le_max_tx_octets < max_acl_data_packet_length){
            max_acl_data_packet_length = connection->le_max_tx_octets;
        }
    }
#endif")
  string(REPLACE "${_hci_frag_old}" "${_hci_frag_new}" _hci_patched "${_hci_orig}")
  if (NOT _hci_orig STREQUAL _hci_patched)
    if (_btstack_fetched)
      file(WRITE "${_btstack_hci_c}" "${_hci_patched}")
    else()
      message(WARNING "External SWITCH2CON_BTSTACK_ROOT (${_btstack_hci_c}) does not include the Realtek DLE LE ACL fragmentation patch.")
    endif()
  else()
    string(FIND "${_hci_orig}" "manufacturer == 0x005du" _hci_already_patched)
    if (_hci_already_patched EQUAL -1)
      message(WARNING "Could not locate ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS block in ${_btstack_hci_c}; Realtek DLE LE ACL fragmentation patch was NOT applied.")
    endif()
  endif()
endif()

# 2. Standalone Asio
FetchContent_Declare(
  asio
  GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
  GIT_TAG        asio-1-30-2
  GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(asio)

set(ASIO_INCLUDE_DIR "${asio_SOURCE_DIR}/asio/include" CACHE PATH "Asio include path" FORCE)
if (NOT TARGET asio::asio)
  add_library(asio INTERFACE)
  target_include_directories(asio INTERFACE "${asio_SOURCE_DIR}/asio/include")
  target_compile_definitions(asio INTERFACE
    ASIO_STANDALONE
    _WIN32_WINNT=0x0A00
    WIN32_LEAN_AND_MEAN
    NOMINMAX
  )
  if (WIN32)
    target_link_libraries(asio INTERFACE ws2_32 mswsock)
  endif()
  add_library(asio::asio ALIAS asio)
endif()

# 3. CrowCpp/Crow
set(CROW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CROW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CROW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(CROW_INSTALL OFF CACHE BOOL "" FORCE)
set(CROW_USE_BOOST OFF CACHE BOOL "" FORCE)
set(CROW_ENABLE_COMPRESSION OFF CACHE BOOL "" FORCE)
set(CROW_ENABLE_SSL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
  Crow
  GIT_REPOSITORY https://github.com/CrowCpp/Crow.git
  GIT_TAG        v1.2.1.2
  GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(Crow)

# 4. nlohmann/json
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG        v3.11.3
  GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(nlohmann_json)
