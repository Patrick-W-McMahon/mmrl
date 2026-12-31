cmake_minimum_required(VERSION 3.16)
project(MMRL VERSION 0.7.0 LANGUAGES C CXX)

# Built-in network transport: WinHTTP on Windows, libcurl elsewhere.
# AUTO picks one and falls back to NONE when libcurl is missing; with NONE,
# hosts must pass a fetch callback.
set(MMRL_TRANSPORT "AUTO" CACHE STRING "Built-in transport: AUTO, WINHTTP, CURL or NONE")
set_property(CACHE MMRL_TRANSPORT PROPERTY STRINGS AUTO WINHTTP CURL NONE)

set(mmrl_transport "${MMRL_TRANSPORT}")
if(mmrl_transport STREQUAL "AUTO")
    if(WIN32)
        set(mmrl_transport WINHTTP)
    else()
        find_package(CURL QUIET)
        if(CURL_FOUND)
            set(mmrl_transport CURL)
        else()
            message(WARNING "libcurl was not found, so MMRL is built without a transport. "
                            "Install libcurl's development files, or pass a fetch callback.")
            set(mmrl_transport NONE)
        endif()
    endif()
endif()
if(mmrl_transport STREQUAL "CURL")
    find_package(CURL REQUIRED)
    set(mmrl_transport_source src/transport_curl.cpp)
elseif(mmrl_transport STREQUAL "WINHTTP")
    if(NOT WIN32)
        message(FATAL_ERROR "MMRL_TRANSPORT=WINHTTP needs Windows")
    endif()
    set(mmrl_transport_source src/transport_winhttp.cpp)
elseif(mmrl_transport STREQUAL "NONE")
    set(mmrl_transport_source src/transport_none.cpp)
else()
    message(FATAL_ERROR "MMRL_TRANSPORT must be AUTO, WINHTTP, CURL or NONE")
endif()
message(STATUS "MMRL transport: ${mmrl_transport}")

# The generic adapter is compiled into the library.
set(mmrl_generic_cpp "${CMAKE_CURRENT_BINARY_DIR}/generic_lua.cpp")
add_custom_command(
    OUTPUT "${mmrl_generic_cpp}"
    COMMAND "${CMAKE_COMMAND}" -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/src/generic.lua
            -DOUTPUT=${mmrl_generic_cpp} -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS src/generic.lua cmake/embed.cmake
    COMMENT "Embedding the generic adapter"
    VERBATIM)
# So are the page helpers every adapter gets.
set(mmrl_helpers_cpp "${CMAKE_CURRENT_BINARY_DIR}/helpers_lua.cpp")
add_custom_command(
    OUTPUT "${mmrl_helpers_cpp}"
    COMMAND "${CMAKE_COMMAND}" -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/src/helpers.lua
            -DOUTPUT=${mmrl_helpers_cpp} -DNAME=kHelpersLua -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS src/helpers.lua cmake/embed.cmake
    COMMENT "Embedding the adapter page helpers"
    VERBATIM)
add_custom_target(mmrl_generic_lua DEPENDS "${mmrl_generic_cpp}" "${mmrl_helpers_cpp}")

# Keep floating-point results the same as Python's (no fused multiply-add).
if(NOT MSVC)
    add_compile_options(-ffp-contract=off)
endif()

set(MMRL_SOURCES
    src/mmrl.cpp
    src/mmrl_offline/checked_math.cpp
    src/mmrl_offline/resource_budget_plan.cpp
    src/mmrl_offline/weighted_progress.cpp
    src/mmrl_offline/workload_config.cpp
    src/mmrl_offline/diagnostic_ring.cpp
    src/mmrl_offline/bounded_byte_buffer.cpp
    src/mmrl_offline/result_collector.cpp
    src/mmrl_offline/chunk_sequence_assembler.cpp
    src/mmrl_offline/terminal_ack_ledger.cpp
    src/mmrl_offline/retiring_lease_ledger.cpp
    src/mmrl_offline/cancellable_ticket_queue.cpp
    src/adapter.cpp
    src/result_reader.cpp
    src/result.cpp
    src/format_sort.cpp
    src/format_select.cpp
    src/selection.cpp
    src/json_write.cpp
    src/json_read.cpp
    src/outtmpl.cpp
    src/xml.cpp
    src/manifest.cpp
    src/manifest_lua.cpp
    src/piff.cpp
    src/aes.cpp
    src/download.cpp
    src/process.cpp
    src/ffmpeg.cpp
    src/shlex.cpp
    src/match_filter.cpp
    src/postprocessors.cpp
    src/dfxp.cpp
    src/pyregex.cpp
    src/regex.cpp
    src/regex_lua.cpp
    src/pyconv.cpp
    src/dates.cpp
    src/page_helpers.cpp
    src/metadata.cpp
    src/chapters.cpp
    src/postprocess.cpp
    src/extras.cpp
    src/oserror.cpp
    src/url.cpp
    src/cookies.cpp
    src/cache.cpp
    src/fetch.cpp
    src/local_url.cpp
    src/headers.cpp
    src/sqlite.cpp
    src/browser.cpp
    src/crypto.cpp
    src/netrc.cpp
    src/login.cpp
    src/traffic.cpp
    src/fs.cpp
    src/lua_build.cpp
    ${mmrl_transport_source}
    "${mmrl_generic_cpp}"
    "${mmrl_helpers_cpp}"
)

add_library(mmrl_static STATIC ${MMRL_SOURCES})
add_library(mmrl_shared SHARED ${MMRL_SOURCES})
foreach(target mmrl_static mmrl_shared)
    add_dependencies(${target} mmrl_generic_lua)
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua")
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_definitions(${target} PRIVATE MMRL_VERSION_STRING="${PROJECT_VERSION}")
    set_target_properties(${target} PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /EHsc /utf-8)
    endif()
    if(mmrl_transport STREQUAL "CURL")
        target_link_libraries(${target} PRIVATE CURL::libcurl)
    elseif(mmrl_transport STREQUAL "WINHTTP")
        target_link_libraries(${target} PRIVATE winhttp)
    endif()
    # Chromium's cookie key on Windows is protected with DPAPI (CryptUnprotectData), and
    # file: URLs read the registry's file types (advapi32), as Python's mimetypes does.
    if(WIN32)
        target_link_libraries(${target} PRIVATE crypt32 advapi32)
    endif()
    # Fragments are fetched on threads with -N, and WinHTTP's request timeout runs on a timer thread.
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PRIVATE Threads::Threads)
endforeach()
target_compile_definitions(mmrl_shared PRIVATE MMRL_BUILD_SHARED INTERFACE MMRL_USE_SHARED)

# The mmrl command: its option parser and settings, and the program.
add_library(mmrl_cli STATIC cli/optparse.cpp cli/options.cpp cli/config.cpp cli/args.cpp cli/run.cpp cli/listing.cpp cli/style.cpp)
target_link_libraries(mmrl_cli PUBLIC mmrl_static)
target_include_directories(mmrl_cli
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/cli" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(mmrl_cli PUBLIC cxx_std_17)
target_compile_definitions(mmrl_cli PRIVATE MMRL_VERSION_STRING="${PROJECT_VERSION}")
set_target_properties(mmrl_cli PROPERTIES CXX_EXTENSIONS OFF)
add_executable(mmrl cli/main.cpp)
target_link_libraries(mmrl PRIVATE mmrl_cli)
set_target_properties(mmrl PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(mmrl_cli PRIVATE /EHsc /utf-8)
    target_compile_options(mmrl PRIVATE /EHsc /utf-8)
endif()
# The site adapters go beside the mmrl command, where it looks for them.
add_custom_command(TARGET mmrl POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/adapters" "$<TARGET_FILE_DIR:mmrl>/adapters")

include(CTest)
if(BUILD_TESTING)
    foreach(flavor static shared)
        add_executable(mmrl_c_${flavor} tests/link_c.c)
        add_executable(mmrl_cpp_${flavor} tests/link_cpp.cpp)
        add_executable(mmrl_discover_${flavor} tests/discover_test.c)
        add_executable(mmrl_download_${flavor} tests/download_test.c)
        target_compile_definitions(mmrl_download_${flavor} PRIVATE
            MMRL_TEST_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}/download_out_${flavor}")
        find_package(Threads REQUIRED) # The test's fetch callback takes a lock.
        target_link_libraries(mmrl_download_${flavor} PRIVATE Threads::Threads)
        add_executable(mmrl_transport_${flavor} tests/transport_test.cpp)
        target_compile_features(mmrl_transport_${flavor} PRIVATE cxx_std_17)
        target_compile_definitions(mmrl_transport_${flavor} PRIVATE
            MMRL_TEST_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}/transport_out_${flavor}")
        if(WIN32)
            target_link_libraries(mmrl_transport_${flavor} PRIVATE ws2_32)
        else()
            find_package(Threads REQUIRED)
            target_link_libraries(mmrl_transport_${flavor} PRIVATE Threads::Threads)
        endif()
        foreach(test discover download transport)
            target_compile_definitions(mmrl_${test}_${flavor} PRIVATE
                MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        endforeach()
        foreach(test c cpp discover download transport)
            set(name mmrl_${test}_${flavor})
            target_link_libraries(${name} PRIVATE mmrl_${flavor})
            add_test(NAME ${name} COMMAND ${name})
        endforeach()
        set_tests_properties(mmrl_transport_${flavor} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    endforeach()

    # file: and data: URLs are checked against what yt-dlp's own urlopen answered.
    add_executable(mmrl_local_url_test tests/local_url_test.cpp)
    target_include_directories(mmrl_local_url_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_local_url_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_local_url_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    target_link_libraries(mmrl_local_url_test PRIVATE mmrl_static)
    if(MSVC)
        target_compile_options(mmrl_local_url_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_local_url_test COMMAND mmrl_local_url_test)

    # Synthetic offline contracts; no transport, adapter or media I/O.
    foreach(component checked_math resource_budget_plan weighted_progress workload_config diagnostic_ring bounded_byte_buffer result_collector chunk_sequence_assembler terminal_ack_ledger retiring_lease_ledger terminal_lease_integration cancellable_ticket_queue attempt_fenced_collector)
        set(name mmrl_offline_${component}_test)
        add_executable(${name} tests/offline_${component}_test.cpp)
        target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_features(${name} PRIVATE cxx_std_17)
        target_link_libraries(${name} PRIVATE mmrl_static)
        if(component STREQUAL "result_collector" OR component STREQUAL "terminal_ack_ledger" OR component STREQUAL "retiring_lease_ledger" OR component STREQUAL "terminal_lease_integration" OR component STREQUAL "cancellable_ticket_queue" OR component STREQUAL "attempt_fenced_collector")
            target_link_libraries(${name} PRIVATE Threads::Threads)
        endif()
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 30 LABELS "offline")
    endforeach()

    # Sorting and selection are tested directly, without going through Lua.
    add_executable(mmrl_format_test tests/format_test.cpp src/format_sort.cpp src/format_select.cpp src/json_write.cpp)
    target_include_directories(mmrl_format_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_format_test PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(mmrl_format_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_format_test COMMAND mmrl_format_test)

    # Output templates are checked against cases yt-dlp itself wrote.
    add_executable(mmrl_outtmpl_test tests/outtmpl_test.cpp src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_outtmpl_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_outtmpl_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_outtmpl_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_outtmpl_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_outtmpl_test COMMAND mmrl_outtmpl_test)

    # HLS, DASH and Smooth Streaming manifests are checked against cases yt-dlp itself wrote.
    add_executable(mmrl_manifest_test tests/manifest_test.cpp src/manifest.cpp src/xml.cpp src/url.cpp
        src/outtmpl.cpp src/json_write.cpp src/json_read.cpp src/piff.cpp src/aes.cpp)
    target_include_directories(mmrl_manifest_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_manifest_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_manifest_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_manifest_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_manifest_test COMMAND mmrl_manifest_test)

    # The cookie jar is checked against cases yt-dlp's own cookie jar wrote.
    add_executable(mmrl_cookies_test tests/cookies_test.cpp src/cookies.cpp src/url.cpp src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_cookies_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_cookies_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_cookies_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_cookies_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_cookies_test COMMAND mmrl_cookies_test)

    add_executable(mmrl_netrc_test tests/netrc_test.cpp src/netrc.cpp src/url.cpp src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_netrc_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_netrc_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_netrc_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_netrc_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_netrc_test COMMAND mmrl_netrc_test)

    # Regular expressions are checked against what Python's re does with the same patterns.
    add_executable(mmrl_regex_test tests/regex_test.cpp src/regex.cpp src/json_read.cpp src/json_write.cpp)
    target_include_directories(mmrl_regex_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_regex_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_regex_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_regex_test PRIVATE /EHsc /utf-8 /bigobj)
    endif()
    add_test(NAME mmrl_regex_test COMMAND mmrl_regex_test)

    # The SQLite reader is checked against files Python's sqlite3 wrote and what it reads back.
    add_executable(mmrl_sqlite_test tests/sqlite_test.cpp src/sqlite.cpp src/url.cpp src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_sqlite_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_sqlite_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_sqlite_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_sqlite_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_sqlite_test COMMAND mmrl_sqlite_test)

    # Firefox, Safari and Chromium cookies are checked against what yt-dlp itself reads from the same files.
    add_executable(mmrl_browser_test tests/browser_test.cpp src/browser.cpp src/sqlite.cpp src/cookies.cpp src/oserror.cpp src/url.cpp
        src/outtmpl.cpp src/json_write.cpp src/json_read.cpp src/crypto.cpp src/aes.cpp src/process.cpp src/shlex.cpp)
    target_include_directories(mmrl_browser_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_browser_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_browser_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_browser_test PRIVATE /EHsc /utf-8)
    endif()
    if(WIN32)
        target_link_libraries(mmrl_browser_test PRIVATE crypt32)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(mmrl_browser_test PRIVATE Threads::Threads)
    endif()
    add_test(NAME mmrl_browser_test COMMAND mmrl_browser_test)

    # Subtitle choice and the files written beside a video are checked against cases yt-dlp itself wrote.
    add_executable(mmrl_extras_test tests/extras_test.cpp src/extras.cpp src/dates.cpp src/pyconv.cpp src/regex.cpp src/oserror.cpp src/url.cpp src/ffmpeg.cpp src/shlex.cpp src/process.cpp
        src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_extras_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_extras_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_extras_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_extras_test PRIVATE /EHsc /utf-8)
    endif()
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(mmrl_extras_test PRIVATE Threads::Threads)
    endif()
    add_test(NAME mmrl_extras_test COMMAND mmrl_extras_test)

    # ffmpeg postprocessors are checked against cases yt-dlp itself wrote, with a fake ffmpeg.
    add_executable(mmrl_pp_test tests/pp_test.cpp src/ffmpeg.cpp src/shlex.cpp src/postprocessors.cpp src/dfxp.cpp src/xml.cpp src/process.cpp
        src/outtmpl.cpp src/json_write.cpp src/json_read.cpp src/chapters.cpp src/pyregex.cpp src/manifest.cpp src/url.cpp)
    target_include_directories(mmrl_pp_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_pp_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_pp_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
        MMRL_TEST_CMAKE="${CMAKE_COMMAND}")
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(mmrl_pp_test PRIVATE Threads::Threads)
    endif()
    if(MSVC)
        target_compile_options(mmrl_pp_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_pp_test COMMAND mmrl_pp_test)

    # --parse-metadata, --replace-in-metadata and their Python regexes are checked against cases yt-dlp itself wrote.
    add_executable(mmrl_metadata_test tests/metadata_test.cpp src/metadata.cpp src/pyregex.cpp src/process.cpp
        src/outtmpl.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_metadata_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_metadata_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_metadata_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_metadata_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_metadata_test COMMAND mmrl_metadata_test)

    # --remove-chapters, SponsorBlock and the chapters ModifyChapters makes, against cases yt-dlp itself wrote.
    add_executable(mmrl_chapters_test tests/chapters_test.cpp src/chapters.cpp src/pyregex.cpp src/process.cpp
        src/outtmpl.cpp src/manifest.cpp src/xml.cpp src/url.cpp src/json_write.cpp src/json_read.cpp)
    target_include_directories(mmrl_chapters_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(mmrl_chapters_test PRIVATE cxx_std_17)
    target_compile_definitions(mmrl_chapters_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_chapters_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_chapters_test COMMAND mmrl_chapters_test)

    add_executable(mmrl_cli_options_test tests/cli_options_test.cpp)
    target_link_libraries(mmrl_cli_options_test PRIVATE mmrl_cli)
    target_compile_definitions(mmrl_cli_options_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_cli_options_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_cli_options_test COMMAND mmrl_cli_options_test)

    add_executable(mmrl_match_filter_test tests/match_filter_test.cpp)
    target_link_libraries(mmrl_match_filter_test PRIVATE mmrl_cli)
    target_compile_definitions(mmrl_match_filter_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_match_filter_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_match_filter_test COMMAND mmrl_match_filter_test)

    add_executable(mmrl_cli_run_test tests/cli_run_test.cpp)
    target_link_libraries(mmrl_cli_run_test PRIVATE mmrl_cli)
    target_compile_definitions(mmrl_cli_run_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(MSVC)
        target_compile_options(mmrl_cli_run_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_cli_run_test COMMAND mmrl_cli_run_test)

    add_executable(mmrl_site_test tests/site_test.cpp)
    target_link_libraries(mmrl_site_test PRIVATE mmrl_cli)
    target_compile_definitions(mmrl_site_test PRIVATE MMRL_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
                               MMRL_ADAPTERS="${CMAKE_CURRENT_SOURCE_DIR}/adapters")
    if(MSVC)
        target_compile_options(mmrl_site_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_site_test COMMAND mmrl_site_test)
    # The replay of every site case grows with each adapter, and sanitizer builds run it several times slower than
    # a plain build, past CTest's default limit of 1500 seconds.
    set_tests_properties(mmrl_site_test PROPERTIES TIMEOUT 3600)

    add_executable(mmrl_cli_style_test tests/cli_style_test.cpp)
    target_link_libraries(mmrl_cli_style_test PRIVATE mmrl_cli)
    if(MSVC)
        target_compile_options(mmrl_cli_style_test PRIVATE /EHsc /utf-8)
    endif()
    add_test(NAME mmrl_cli_style_test COMMAND mmrl_cli_style_test)
endif()
