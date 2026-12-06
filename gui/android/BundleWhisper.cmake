if(NOT EXISTS "${REMAI_ANDROID_WHISPER_MODEL}")
    message(FATAL_ERROR "Whisper source model not found: ${REMAI_ANDROID_WHISPER_MODEL}")
endif()

# Use the Qt version selected by this build and add only the model packaging rule.
set(qt_gradle "${QT6_INSTALL_PREFIX}/src/android/templates/build.gradle")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${qt_gradle}")
file(READ "${qt_gradle}" gradle)
string(APPEND gradle "\nandroid.androidResources.noCompress += ['bin']\n")
set(package_source "${CMAKE_CURRENT_BINARY_DIR}/package-with-whisper")
file(MAKE_DIRECTORY "${package_source}/assets")
file(GLOB_RECURSE package_files CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/package-source"
    "${CMAKE_CURRENT_SOURCE_DIR}/package-source/*")
foreach(path IN LISTS package_files)
    configure_file("package-source/${path}" "${package_source}/${path}" COPYONLY)
endforeach()
file(GENERATE OUTPUT "${package_source}/build.gradle" CONTENT "${gradle}")

# Build the quantizer for the build host in its own, non-cross-compiled tree.
set(host_build "${CMAKE_CURRENT_BINARY_DIR}/whisper-host")
set(quantizer "${host_build}/bin/whisper-quantize")
file(GLOB_RECURSE quantizer_sources CONFIGURE_DEPENDS
    "${REMAI_WHISPER_SOURCE_DIR}/*.c" "${REMAI_WHISPER_SOURCE_DIR}/*.cpp"
    "${REMAI_WHISPER_SOURCE_DIR}/*.h" "${REMAI_WHISPER_SOURCE_DIR}/*.hpp"
    "${REMAI_WHISPER_SOURCE_DIR}/CMakeLists.txt" "${REMAI_WHISPER_SOURCE_DIR}/*.cmake")
add_custom_command(OUTPUT "${quantizer}"
    COMMAND "${CMAKE_COMMAND}" -S "${REMAI_WHISPER_SOURCE_DIR}" -B "${host_build}"
        -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=OFF
        -DWHISPER_BUILD_EXAMPLES=ON -DWHISPER_BUILD_TESTS=OFF -DWHISPER_BUILD_SERVER=OFF
    COMMAND "${CMAKE_COMMAND}" --build "${host_build}" --target whisper-quantize --parallel 4
    DEPENDS ${quantizer_sources} "${CMAKE_CURRENT_LIST_FILE}"
    COMMENT "Building the host Whisper quantizer" VERBATIM)

set(quantization q5_0)
set(model_asset "${package_source}/assets/remai-whisper.bin")
set(model_recipe "${CMAKE_CURRENT_BINARY_DIR}/whisper-model-recipe.txt")
file(GENERATE OUTPUT "${model_recipe}"
    CONTENT "${REMAI_ANDROID_WHISPER_MODEL}\n${REMAI_ANDROID_WHISPER_SHA256}\n${quantization}\n")
add_custom_command(OUTPUT "${model_asset}"
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUT=${REMAI_ANDROID_WHISPER_MODEL}" "-DSHA256=${REMAI_ANDROID_WHISPER_SHA256}"
        "-DQUANTIZER=${quantizer}" "-DOUTPUT=${model_asset}" "-DQUANTIZATION=${quantization}"
        -P "${CMAKE_CURRENT_LIST_DIR}/QuantizeWhisper.cmake"
    DEPENDS "${quantizer}" "${REMAI_ANDROID_WHISPER_MODEL}" "${model_recipe}"
        "${CMAKE_CURRENT_LIST_DIR}/QuantizeWhisper.cmake"
    COMMENT "Quantizing the bundled Whisper model" VERBATIM)
add_custom_target(remai_bundled_whisper DEPENDS "${model_asset}")
add_dependencies(remclaude_gui_android remai_bundled_whisper)
target_compile_definitions(remclaude_gui_android PRIVATE REMAI_BUNDLED_WHISPER)
set_property(TARGET remclaude_gui_android APPEND PROPERTY LINK_DEPENDS "${model_asset}")
