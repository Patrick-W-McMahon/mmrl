# Writes a C++ file that holds INPUT's bytes as mmrl::kGenericLua.
# Run as: cmake -DINPUT=... -DOUTPUT=... -P embed.cmake
file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" hex_length)
math(EXPR size "${hex_length} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
file(WRITE "${OUTPUT}.tmp" "/* Generated from src/generic.lua. Do not edit. */\n#include <cstddef>\n\nnamespace mmrl {\n\nextern const unsigned char kGenericLua[] = {\n${bytes}0x00};\nextern const std::size_t kGenericLuaSize = ${size};\n\n}  // namespace mmrl\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT}.tmp" "${OUTPUT}")
file(REMOVE "${OUTPUT}.tmp")
