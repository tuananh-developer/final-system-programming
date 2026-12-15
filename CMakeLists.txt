cmake_minimum_required(VERSION 3.10.0)

project(final_system_programming
    VERSION 0.1.0
    LANGUAGES C
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(final_system_programming
    src/main.c
    src/file_copy.c
    src/directory_copy.c
    src/interactive_copy.c
    src/metadata.c
)

target_include_directories(final_system_programming
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(final_system_programming
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

include(CTest)

if(BUILD_TESTING)
    # Use a separate executable so test-only syscall wrappers never affect
    # the production executable.
    add_executable(test_file_copy
        tests/test_file_copy.c
        src/file_copy.c
    )

    target_include_directories(test_file_copy
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )

    target_compile_options(test_file_copy
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
       CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_file_copy
            PRIVATE COPY_TEST_WRAP_SYSCALLS=1
        )
        # CMake 3.10 compatibility: target_link_options() requires CMake 3.13+.
        set_property(TARGET test_file_copy APPEND_STRING PROPERTY LINK_FLAGS
            " -Wl,--wrap=read -Wl,--wrap=write -Wl,--wrap=close -Wl,--wrap=lstat")
    else()
        message(WARNING
            "The test executable will run functional tests only; syscall "
            "fault injection requires Linux with a GNU-compatible linker.")
    endif()

    add_test(NAME file_copy COMMAND test_file_copy)
    set_tests_properties(file_copy PROPERTIES TIMEOUT 10)

    add_executable(test_directory_merge
        tests/test_directory_merge.c
        src/interactive_copy.c
        src/directory_copy.c
        src/file_copy.c
    )

    target_include_directories(test_directory_merge
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )

    target_compile_options(test_directory_merge
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
       CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_directory_merge
            PRIVATE COPY_TEST_WRAP_SYSCALLS=1
        )
        set_property(TARGET test_directory_merge APPEND_STRING PROPERTY LINK_FLAGS
            " -Wl,--wrap=read -Wl,--wrap=write -Wl,--wrap=fsync -Wl,--wrap=ftruncate")
    endif()

    add_test(NAME directory_merge COMMAND test_directory_merge)
    set_tests_properties(directory_merge PROPERTIES TIMEOUT 10)

    add_executable(test_directory_rollback
        tests/test_directory_rollback.c
        src/directory_copy.c
        src/file_copy.c
    )

    target_include_directories(test_directory_rollback
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )

    target_compile_options(test_directory_rollback
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
       CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_directory_rollback
            PRIVATE COPY_TEST_WRAP_SYSCALLS=1
        )
        set_property(TARGET test_directory_rollback APPEND_STRING PROPERTY LINK_FLAGS
            " -Wl,--wrap=read")
    endif()

    add_test(NAME directory_rollback COMMAND test_directory_rollback)
    set_tests_properties(directory_rollback PROPERTIES TIMEOUT 10)

    add_test(
        NAME cli_integration
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.sh
                $<TARGET_FILE:final_system_programming>
    )
    set_tests_properties(cli_integration PROPERTIES TIMEOUT 20)
endif()

set(CPACK_PROJECT_NAME ${PROJECT_NAME})
set(CPACK_PROJECT_VERSION ${PROJECT_VERSION})
include(CPack)
