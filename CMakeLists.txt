cmake_minimum_required(VERSION 3.16)
project(Compiler LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(Compiler
    src/driver/semantic_main.cpp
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

target_include_directories(Compiler PRIVATE include)
