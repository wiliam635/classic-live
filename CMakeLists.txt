cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
project(ClassicLive VERSION 1.4.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    add_compile_options(/utf-8)
endif()

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.0 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# separação de faixas: demucs.cpp (MIT) + Eigen, compilados como biblioteca própria
FetchContent_Declare(demucscpp GIT_REPOSITORY https://github.com/sevagh/demucs.cpp.git
    GIT_TAG 4edae497a114de1ccb17ac9b4a2b8fc0144714d7 GIT_SUBMODULES vendor/eigen SOURCE_SUBDIR nao-usar)
FetchContent_MakeAvailable(demucscpp)
file(GLOB DEMUCS_SOURCES "${demucscpp_SOURCE_DIR}/src/*.cpp")
add_library(stems STATIC ${DEMUCS_SOURCES} Source/Separator.cpp)
target_include_directories(stems PUBLIC Source PRIVATE "${demucscpp_SOURCE_DIR}/src")
target_include_directories(stems SYSTEM PRIVATE "${demucscpp_SOURCE_DIR}/vendor/eigen")
target_compile_definitions(stems PRIVATE NDEBUG _USE_MATH_DEFINES)
if(MSVC)
    target_compile_options(stems PRIVATE /O2 /fp:fast /bigobj /arch:AVX2 /w)
else()
    target_compile_options(stems PRIVATE -O3 -fno-math-errno -freciprocal-math -fno-signed-zeros -w)
endif()

juce_add_gui_app(ClassicLive
    PRODUCT_NAME "Classic Live"
    COMPANY_NAME "Classic"
    BUNDLE_ID "com.classic.live"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
    DOCUMENT_EXTENSIONS classiclive
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "O Classic Live usa a entrada de áudio para tocar instrumentos e microfones com efeitos.")

set(CLASSIC_SOURCES Source/Engine.cpp Source/Host.cpp Source/Stems.cpp)
set(CLASSIC_DEFINITIONS
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=1
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1)
set(CLASSIC_LIBRARIES stems juce::juce_cryptography juce::juce_audio_utils juce::juce_audio_processors
    juce::juce_recommended_config_flags)

target_sources(ClassicLive PRIVATE ${CLASSIC_SOURCES} Source/Main.cpp Source/MainComponent.cpp)
target_compile_definitions(ClassicLive PRIVATE ${CLASSIC_DEFINITIONS}
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:ClassicLive,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:ClassicLive,JUCE_VERSION>")
target_link_libraries(ClassicLive PRIVATE ${CLASSIC_LIBRARIES})

enable_testing()
juce_add_console_app(ClassicLiveTests)
target_sources(ClassicLiveTests PRIVATE ${CLASSIC_SOURCES} Tests/EngineTests.cpp)
target_compile_definitions(ClassicLiveTests PRIVATE ${CLASSIC_DEFINITIONS})
# só o teste usa o laço de mensagens manual
target_compile_definitions(ClassicLiveTests PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(ClassicLiveTests PRIVATE ${CLASSIC_LIBRARIES})
add_test(NAME engine COMMAND ClassicLiveTests)
