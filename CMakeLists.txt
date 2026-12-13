cmake_minimum_required(VERSION 3.16)
project(ec LANGUAGES CXX)

add_executable(ecc
    src/main.cpp
    src/pipeline.cpp
	src/parser.cpp
	src/semantic.cpp

    include/ec/model.hpp
    include/ec/pipeline.hpp
	include/ec/parser.hpp
	include/ec/semantic.hpp
)
target_include_directories(ecc PRIVATE include)
target_compile_features(ecc PRIVATE cxx_std_17)
set_target_properties(ecc PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(ecc PRIVATE /W4 /utf-8)
else()
    target_compile_options(ecc PRIVATE -Wall -Wextra -Wpedantic)
endif()
