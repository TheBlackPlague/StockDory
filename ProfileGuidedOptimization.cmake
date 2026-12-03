function (ProfileGuidedExecutable TARGET BITCODE)
    if (NOT LLVM_PROFDATA)
        find_program(LLVM_PROFDATA NAMES llvm-profdata REQUIRED)
    endif ()

    set(DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/PGO)

    file(MAKE_DIRECTORY ${DIRECTORY})

    string(TOUPPER "${CMAKE_BUILD_TYPE}" BUILD_TYPE)

    separate_arguments(FLAGS NATIVE_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${BUILD_TYPE}}")

    set(PROFILE_RAW  ${DIRECTORY}/Raw         )
    set(PROFILE_DATA ${DIRECTORY}/pgo.profdata)

    set(INSTRUMENTED_OBJECT ${DIRECTORY}/Instrumented.o)
    set(   OPTIMIZED_OBJECT ${DIRECTORY}/Optimized.o   )

    target_compile_options(${BITCODE} PRIVATE -emit-llvm -Xclang -disable-llvm-passes)

    add_custom_command(
            OUTPUT  ${INSTRUMENTED_OBJECT}
            COMMAND ${CMAKE_CXX_COMPILER} ${FLAGS} -fprofile-generate=${PROFILE_RAW}
                    -x ir -c $<TARGET_OBJECTS:${BITCODE}> -o ${INSTRUMENTED_OBJECT}
            DEPENDS ${BITCODE} $<TARGET_OBJECTS:${BITCODE}>
            VERBATIM
    )

    add_executable(${TARGET}Instrumented ${INSTRUMENTED_OBJECT})

    target_link_options(${TARGET}Instrumented PRIVATE -fprofile-generate=${PROFILE_RAW})

    add_custom_command(
            OUTPUT  ${PROFILE_DATA}
            COMMAND ${CMAKE_COMMAND} -E rm -rf ${PROFILE_RAW}
            COMMAND ${TARGET}Instrumented bench
            COMMAND ${LLVM_PROFDATA} merge -output=${PROFILE_DATA} ${PROFILE_RAW}
            DEPENDS ${TARGET}Instrumented
            VERBATIM
    )

    add_custom_command(
            OUTPUT  ${OPTIMIZED_OBJECT}
            COMMAND ${CMAKE_CXX_COMPILER} ${FLAGS} -fprofile-use=${PROFILE_DATA}
                    -x ir -c $<TARGET_OBJECTS:${BITCODE}> -o ${OPTIMIZED_OBJECT}
            DEPENDS ${BITCODE} $<TARGET_OBJECTS:${BITCODE}> ${PROFILE_DATA}
            VERBATIM
    )

    add_executable(${TARGET} ${OPTIMIZED_OBJECT})

    set_source_files_properties(
            ${INSTRUMENTED_OBJECT} ${OPTIMIZED_OBJECT}
            PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE
    )

    set_target_properties(${TARGET}Instrumented ${TARGET} PROPERTIES LINKER_LANGUAGE CXX)
endfunction ()
