cmake_minimum_required(VERSION 4.5)

project(JustVariables VERSION 1.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(JV_BUILD_TESTS "Build JustVariables test suite" ${PROJECT_IS_TOP_LEVEL})

add_library(jv STATIC)
add_library(jv::jv ALIAS jv)
target_compile_features(jv PUBLIC cxx_std_23)

target_sources(jv
	PUBLIC
		FILE_SET CXX_MODULES
		BASE_DIRS src
		FILES
			src/jv.cppm
			src/types.cppm
	PRIVATE
		FILE_SET internal_modules
		TYPE CXX_MODULES
		BASE_DIRS src
		FILES
			src/utf8.cppm
			src/lexer.cppm
			src/parser.cppm
			src/format.cppm
			src/eval.cppm
	PRIVATE
		src/utf8.cpp
		src/lexer.cpp
		src/parser.cpp
		src/format.cpp
		src/eval.cpp
		src/jv.cpp
)

if(JV_BUILD_TESTS)
	enable_testing()
	add_executable(jv_tests tests/test_jv.cpp)
	target_link_libraries(jv_tests PRIVATE jv::jv)
	add_test(NAME jv_tests COMMAND jv_tests)
endif()
