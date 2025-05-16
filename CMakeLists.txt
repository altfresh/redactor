cmake_minimum_required(VERSION 3.10)
project(redactor)

function (x_copy_file P_SRC P_DST)
    add_custom_command(
        TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy "${P_SRC}" "${P_DST}"
        VERBATIM
    )
endfunction()

function (x_copy_dir P_SRC P_DST)
    add_custom_command(
        TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${P_SRC}" "${P_DST}"
        VERBATIM
    )
endfunction()

add_subdirectory(vendored/wasm3 EXCLUDE_FROM_ALL)
add_subdirectory(vendored/SDL EXCLUDE_FROM_ALL)
add_library(toml STATIC
    vendored/toml-c/toml.c)

set(SDLTTF_VENDORED ON) 
add_subdirectory(vendored/SDL_ttf EXCLUDE_FROM_ALL)

set(SDLIMAGE_VENDORED ON)
set(SDLIMAGE_AVIF OFF)
set(SDLIMAGE_BMP OFF)
set(SDLIMAGE_JPEG OFF)
set(SDLIMAGE_WEBP OFF)
add_subdirectory(vendored/SDL_image EXCLUDE_FROM_ALL)

set(SOURCES
    src/Boot/Boot_Redactor.cpp
    src/Redactor/Redactor_All.cpp
    src/Basics/Basics_All.cpp
    src/UI/UI_All.cpp
    src/Doctor/Doctor_All.cpp
    src/Edit/Edit_All.cpp
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
add_executable(${PROJECT_NAME} ${SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE src vendored/toml-c)
target_compile_options(${PROJECT_NAME} PRIVATE -fsanitize=address)

if(EMSCRIPTEN)
    set(CMAKE_EXECUTABLE_SUFFIX ".html" CACHE INTERNAL "")
    target_link_libraries(${PROJECT_NAME} PRIVATE "--preload-file ../assets")
elseif()
    x_copy_dir("${CMAKE_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:${PROJECT_NAME}>/assets")
endif()

if(WIN32)
    x_copy_file($<TARGET_FILE:SDL3_image::SDL3_image-shared> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
    x_copy_file($<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
    x_copy_file($<TARGET_FILE:SDL3_ttf::SDL3_ttf-shared> $<TARGET_FILE_DIR:${PROJECT_NAME}>)
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image m3 toml)
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image m3 m toml)
endif()
