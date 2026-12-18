if(NOT DEFINED INPUT_FILE OR NOT DEFINED OUTPUT_FILE)
  message(FATAL_ERROR "EmbedGuiAsset.cmake requires INPUT_FILE and OUTPUT_FILE.")
endif()

file(READ "${INPUT_FILE}" _hex HEX)
string(LENGTH "${_hex}" _hex_len)

set(_bytes_list "")
if(_hex_len GREATER 0)
  string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1, " _bytes_list "${_hex}")
endif()

get_filename_component(_out_dir "${OUTPUT_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")

set(_header_content "#pragma once\n\n#include <cstddef>\n#include <string_view>\n\nnamespace switch2con {\n\ninline constexpr unsigned char kGuiIndexHtmlBytes[] = {\n  ${_bytes_list}\n  0x00\n};\n\ninline constexpr std::size_t kGuiIndexHtmlSize = sizeof(kGuiIndexHtmlBytes) - 1;\n\ninline std::string_view gui_index_html() noexcept {\n  return std::string_view(reinterpret_cast<const char*>(kGuiIndexHtmlBytes), kGuiIndexHtmlSize);\n}\n\n}  // namespace switch2con\n")

file(WRITE "${OUTPUT_FILE}" "${_header_content}")
