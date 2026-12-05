cmake_minimum_required(VERSION 3.16)
project(Compiler LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(compiler_core STATIC
    src/common/error_sink.cpp
    src/common/text_io.cpp
    src/lexer/lexer.cpp
    src/parser/parser.cpp
    src/semantic/symbol_table.cpp
    src/semantic/semantic_analyzer.cpp
    src/codegen/mips_code_generator.cpp
    src/codegen/ir.cpp
    src/codegen/mips_emitter.cpp
)

target_include_directories(compiler_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# add_executable(Compiler src/driver/lexer_main.cpp)

# add_executable(Compiler src/driver/parser_main.cpp)
add_executable(Compiler src/driver/semantic_main.cpp)

target_link_libraries(Compiler PRIVATE compiler_core)
