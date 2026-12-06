cmake_minimum_required(VERSION 3.21)
project(remclaude_gui VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Multimedia Concurrent)

set(REMAI_WHISPER_ENGINE_DIR "" CACHE PATH "Sinophone Engine checkout containing whisper.cpp")
set(REMAI_ANDROID_WHISPER_MODEL "" CACHE FILEPATH "Original Whisper model to quantize and bundle in the Android APK")
string(CONCAT default_whisper_sha256
    "1be3a9b2063867b9" "37e64e2ec7483364" "a79917e157fa98c5" "d94b5c1fffea987b")
set(REMAI_ANDROID_WHISPER_SHA256 "${default_whisper_sha256}"
    CACHE STRING "Expected SHA-256 of the original model")
if(REMAI_ANDROID_WHISPER_MODEL AND (NOT ANDROID OR NOT REMAI_WHISPER_ENGINE_DIR))
    message(FATAL_ERROR "Bundling a model requires an Android build with REMAI_WHISPER_ENGINE_DIR set")
endif()
if(REMAI_WHISPER_ENGINE_DIR)
    set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
    set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
    if(ANDROID)
        # Keep the client independent of the NDK's shared OpenMP runtime.
        set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
    endif()
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(REMAI_WHISPER_SOURCE_DIR "${REMAI_WHISPER_ENGINE_DIR}/third_party/whisper.cpp")
    add_subdirectory("${REMAI_WHISPER_SOURCE_DIR}" whisper)
endif()

# ── OpenSSL (crypto backend for libssh2) ──────────────────────────────────────
# Desktop: system libssl-dev. Android: prebuilt KDAB android_openssl (Phase B).
if(ANDROID)
    include(${CMAKE_CURRENT_SOURCE_DIR}/android/openssl.cmake)
else()
    find_package(OpenSSL 3 REQUIRED)
endif()

# ── libssh2 ───────────────────────────────────────────────────────────────────
include(FetchContent)
set(BUILD_SHARED_LIBS        OFF     CACHE BOOL   "" FORCE)
set(BUILD_STATIC_LIBS        ON      CACHE BOOL   "" FORCE)
set(BUILD_EXAMPLES           OFF     CACHE BOOL   "" FORCE)
set(BUILD_TESTING            OFF     CACHE BOOL   "" FORCE)
set(ENABLE_ZLIB_COMPRESSION  OFF     CACHE BOOL   "" FORCE)
set(CRYPTO_BACKEND           OpenSSL CACHE STRING "" FORCE)
FetchContent_Declare(libssh2
    GIT_REPOSITORY https://github.com/libssh2/libssh2.git
    GIT_TAG        libssh2-1.11.1
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(libssh2)

# ── Shared sources (used by both the desktop and the Android target) ─────────
set(REMCLAUDE_CORE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/core/SshWorker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/SshWorker.h
    ${CMAKE_CURRENT_SOURCE_DIR}/core/RemoteSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/RemoteSession.h
    ${CMAKE_CURRENT_SOURCE_DIR}/core/ProfileConnection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/ProfileConnection.h
    ${CMAKE_CURRENT_SOURCE_DIR}/core/ProfileStore.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/ProfileStore.h
    ${CMAKE_CURRENT_SOURCE_DIR}/core/VoiceRecorder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/VoiceRecorder.h
    ${CMAKE_CURRENT_SOURCE_DIR}/core/VoiceInput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/core/VoiceInput.h
)
set(REMCLAUDE_QML_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/ChatScreen.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/ActionButton.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/ConfirmDialog.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/VoiceComboBox.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/SessionsScreen.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/SettingsScreen.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/ProfilesScreen.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/ProfileEditor.qml
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/status.js
    ${CMAKE_CURRENT_SOURCE_DIR}/qml/Icon.qml
)

# Adds core sources, QML resources, includes and libs to an app target.
function(remclaude_setup_target tgt)
    target_sources(${tgt} PRIVATE ${REMCLAUDE_CORE_SOURCES})
    qt_add_resources(${tgt} "qml_res"
        PREFIX "/"
        BASE   "${PROJECT_SOURCE_DIR}"
        FILES  ${REMCLAUDE_QML_FILES})
    target_include_directories(${tgt} PRIVATE ${PROJECT_SOURCE_DIR}/core)
    target_link_libraries(${tgt} PRIVATE
        libssh2::libssh2_static
        Qt6::Core Qt6::Gui Qt6::Quick Qt6::QuickControls2 Qt6::Multimedia Qt6::Concurrent)
    if(TARGET whisper)
        target_sources(${tgt} PRIVATE
            ${PROJECT_SOURCE_DIR}/core/VoiceModel.cpp
            ${PROJECT_SOURCE_DIR}/core/VoiceModel.h)
        target_link_libraries(${tgt} PRIVATE whisper)
        target_compile_definitions(${tgt} PRIVATE REMAI_HAS_WHISPER)
    endif()
endfunction()

if(ANDROID)
    add_subdirectory(android)
else()
    add_subdirectory(desktop)
endif()
