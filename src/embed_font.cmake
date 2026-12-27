# A font file as a C array: INPUT, OUTPUT (a header), SYMBOL.
if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED SYMBOL)
	message(FATAL_ERROR "embed_font.cmake requires INPUT, OUTPUT, and SYMBOL")
endif()

file(READ "${INPUT}" bytes HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
file(WRITE "${OUTPUT}" "#pragma once\n#include <cstdint>\ninline constexpr uint8_t ${SYMBOL}[] = {${bytes}};\n")
