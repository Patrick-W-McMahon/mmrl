# Writes a C++ file that holds INPUT's bytes as mmrl::${NAME} and its size as mmrl::${NAME}Size.
# Run as: cmake -DINPUT=... -DOUTPUT=... -DNAME=kGenericLua -P embed.cmake
if(NOT NAME)
    set(NAME kGenericLua)
endif()
get_filename_component(source_name "${INPUT}" NAME)
file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" hex_length)
math(EXPR size "${hex_length} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
file(WRITE "${OUTPUT}.tmp" "/* Generated from src/${source_name}. Do not edit. */\n#include <cstddef>\n\nnamespace mmrl {\n\nextern const unsigned char ${NAME}[] = {\n${bytes}0x00};\nextern const std::size_t ${NAME}Size = ${size};\n\n}  // namespace mmrl\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT}.tmp" "${OUTPUT}")
file(REMOVE "${OUTPUT}.tmp")
