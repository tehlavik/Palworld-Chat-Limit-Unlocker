cmake_minimum_required(VERSION 3.22)
project(ChatLimitUnlock LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "ChatLimitUnlock must be built with MSVC on Windows.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "ChatLimitUnlock must be built for x64.")
endif()

add_library(ChatLimitUnlock SHARED src/ChatLimitUnlock.cpp)
target_compile_features(ChatLimitUnlock PRIVATE cxx_std_17)
target_compile_definitions(ChatLimitUnlock PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(ChatLimitUnlock PRIVATE /W4 /permissive- /EHsc /utf-8)

set_target_properties(ChatLimitUnlock PROPERTIES
    OUTPUT_NAME "ChatLimitUnlock"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out"
)
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    set_target_properties(ChatLimitUnlock PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${config} "${CMAKE_BINARY_DIR}/out/${config}"
        LIBRARY_OUTPUT_DIRECTORY_${config} "${CMAKE_BINARY_DIR}/out/${config}"
    )
endforeach()

target_link_libraries(ChatLimitUnlock PRIVATE Version)
