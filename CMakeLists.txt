cmake_minimum_required(VERSION 3.10)
project(redactor)

add_subdirectory(vendored/sdl EXCLUDE_FROM_ALL)
add_subdirectory(vendored/sdl_ttf EXCLUDE_FROM_ALL)

add_executable(redactor src/jumbo.c)
target_link_libraries(redactor PRIVATE SDL3::SDL3)
target_link_libraries(redactor PRIVATE SDL3_ttf::SDL3_ttf)

if(WIN32)
    add_custom_command(
        TARGET redactor POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:redactor>
        VERBATIM
    )

    add_custom_command(
        TARGET redactor POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy $<TARGET_FILE:SDL3_ttf::SDL3_ttf-shared> $<TARGET_FILE_DIR:redactor>
        VERBATIM
    )
endif()

