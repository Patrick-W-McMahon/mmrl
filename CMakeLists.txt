cmake_minimum_required(VERSION 3.16)
project(MMRL VERSION 0.1.0 LANGUAGES C CXX)

set(MMRL_SOURCES
    src/mmrl.cpp
    src/adapter.cpp
    src/url.cpp
    src/fs.cpp
    src/lua_build.cpp
)

add_library(mmrl_static STATIC ${MMRL_SOURCES})
add_library(mmrl_shared SHARED ${MMRL_SOURCES})
foreach(target mmrl_static mmrl_shared)
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua")
    target_compile_features(${target} PRIVATE cxx_std_17)
    set_target_properties(${target} PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /EHsc /utf-8)
    endif()
endforeach()
target_compile_definitions(mmrl_shared PRIVATE MMRL_BUILD_SHARED INTERFACE MMRL_USE_SHARED)

include(CTest)
if(BUILD_TESTING)
    foreach(flavor static shared)
        add_executable(mmrl_c_${flavor} tests/link_c.c)
        add_executable(mmrl_cpp_${flavor} tests/link_cpp.cpp)
        add_executable(mmrl_discover_${flavor} tests/discover_test.c)
        target_compile_definitions(mmrl_discover_${flavor} PRIVATE
            MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        foreach(test c cpp discover)
            set(name mmrl_${test}_${flavor})
            target_link_libraries(${name} PRIVATE mmrl_${flavor})
            add_test(NAME ${name} COMMAND ${name})
        endforeach()
    endforeach()
endif()
