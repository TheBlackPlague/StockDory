cmake_minimum_required(VERSION 3.21)

project(StockDory LANGUAGES CXX)

set(CMAKE_CXX_STANDARD          23 )
set(CMAKE_CXX_STANDARD_REQUIRED ON )
set(CMAKE_CXX_EXTENSIONS        OFF)

set(CMAKE_CXX_FLAGS         "${CMAKE_CXX_FLAGS} -flto=full" )
set(CMAKE_CXX_FLAGS_DEBUG   "-Wall -Wextra -g -ftime-report")
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG"                  )

if (NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mno-avx512vnni")
endif ()

set(VERSION  "0.6" )
set(CODENAME "Orca")

option(BUILD_NATIVE     "Build with native optimizations enabled"          ON )
option(BUILD_PGO        "Build with Profile Guided Optimization"           OFF)
option(BUILD_CI         "Build for CI - BUILD_NATIVE/BUILD_PGO is ignored" OFF)
option(BUILD_TUNING     "Build with tunable UCI parameters"                OFF)
option(BUILD_PRODUCTION "Build for production - Version is solidified"     OFF)

set(RELEASE_FILE  "${CMAKE_CURRENT_SOURCE_DIR}/.stockdory-release")
set(REVISION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/.stockdory-revision")

if (EXISTS "${RELEASE_FILE}")
    set(BUILD_PRODUCTION ON)
endif ()

if (NOT BUILD_PRODUCTION)

    if (EXISTS "${REVISION_FILE}")
        file(READ "${REVISION_FILE}" GIT_SHORT_SHA)
        string(STRIP "${GIT_SHORT_SHA}" GIT_SHORT_SHA)
    else()
        execute_process(
                COMMAND git rev-parse --short=10 HEAD
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE GIT_SHORT_SHA
                OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE GIT_REV_PARSE_RESULT
        )

        if (NOT GIT_REV_PARSE_RESULT EQUAL 0)
            message(WARNING "Could not get hash. Is this a Git repository?")
            set(GIT_SHORT_SHA "unknown")
        endif()
    endif()

    set(VERSION "${GIT_SHORT_SHA}")
endif ()

message(STATUS "Building StockDory ${VERSION} (${CODENAME})")

include(Information.cmake)

if (BUILD_CI)
    set(BUILD_NATIVE OFF)
    set(BUILD_PGO    OFF)
endif ()

if (BUILD_NATIVE)
    set(ARCHITECTURE "native")
endif ()

if (APPLE)
    if (NOT ARCHITECTURE MATCHES "native")
        set(ARCHITECTURE_FLAGS "-mcpu=${ARCHITECTURE}")
    elseif (ARCHITECTURE)
        set(ARCHITECTURE_FLAGS "-march=native")
    endif ()
elseif (ARCHITECTURE)
    set(ARCHITECTURE_FLAGS "-march=${ARCHITECTURE}")
endif ()

if (ARCHITECTURE_FLAGS)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${ARCHITECTURE_FLAGS}")
endif ()

include(FetchDependencies.cmake)
include(EmbedFile.cmake)
include(ProfileGuidedOptimization.cmake)

file(GLOB NNModel "src/Engine/Model/*.nnue")

if (NNModel)
    message(STATUS "Embedding NNUE Model: ${NNModel}")
    EmbedFile(
            ${NNModel}
            ${CMAKE_CURRENT_BINARY_DIR}/BuildSystem/Model/NeuralNetworkBinary.h
            NeuralNetworkBinary
    )
endif ()

file(GLOB_RECURSE HEADER "src/*.h")

if (BUILD_PGO)
    add_library(StockDoryBitcode OBJECT src/main.cpp ${HEADER})

    set(SOURCE StockDoryBitcode)
else ()
    add_executable(StockDory src/main.cpp ${HEADER})

    set(SOURCE StockDory)
endif ()

if (BUILD_TUNING)
    target_compile_definitions(${SOURCE} PRIVATE BUILD_TUNING)
endif ()

if (NNModel)
    get_filename_component(NNModelName ${NNModel} NAME_WE)

    target_compile_definitions(${SOURCE} PRIVATE "STOCKDORY_NETWORK_NAME=\"${NNModelName}\"")
endif ()

target_include_directories(${SOURCE} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(${SOURCE} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/BuildSystem)

target_include_directories(${SOURCE} PRIVATE ${fastrange_SOURCE_DIR} ${strutil_SOURCE_DIR})

target_link_libraries(${SOURCE} MantaRay)

target_compile_options(${SOURCE} PRIVATE -Wno-c23-extensions)

if (BUILD_PGO)
    ProfileGuidedExecutable(StockDory StockDoryBitcode)

    set(EXECUTABLES StockDory StockDoryInstrumented)
else ()
    set(EXECUTABLES StockDory)
endif ()

foreach (EXECUTABLE ${EXECUTABLES})
    if (WIN32)
        target_link_libraries(${EXECUTABLE} advapi32)
    else ()
        target_link_libraries(${EXECUTABLE} pthread)
    endif ()
endforeach ()

if (CMAKE_BUILD_TYPE MATCHES "Release")
    message(STATUS "Flags: ${CMAKE_CXX_FLAGS} | ${CMAKE_CXX_FLAGS_RELEASE}")
elseif (CMAKE_BUILD_TYPE MATCHES "Debug")
    message(STATUS "Flags: ${CMAKE_CXX_FLAGS} | ${CMAKE_CXX_FLAGS_DEBUG}")
else ()
    message(STATUS "Flags: ${CMAKE_CXX_FLAGS}")
endif ()
