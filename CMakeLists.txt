cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
project(ClassicLive VERSION 1.16.1 LANGUAGES C CXX)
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

# BPM (Beat This!) e separação de faixas (Spleeter) no ONNX Runtime (MIT). A biblioteca é carregada na hora (Source/BeatThis.cpp);
# aqui só baixamos o pacote oficial para ter os cabeçalhos e copiar a biblioteca para o app.
if(APPLE)
    FetchContent_Declare(onnxruntime
        URL https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-osx-universal2-1.23.2.tgz
        URL_HASH SHA256=49ae8e3a66ccb18d98ad3fe7f5906b6d7887df8a5edd40f49eb2b14e20885809)
    set(ORT_LIBRARY_NAME libonnxruntime.1.23.2.dylib)
elseif(WIN32)
    FetchContent_Declare(onnxruntime
        URL https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-win-x64-1.23.2.zip
        URL_HASH SHA256=0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd)
    set(ORT_LIBRARY_NAME onnxruntime.dll)
endif()
if(DEFINED ORT_LIBRARY_NAME)
    FetchContent_MakeAvailable(onnxruntime)   # só extrai: o pacote não tem CMakeLists
    # o pacote do Mac guarda tudo em ./onnxruntime-osx-…; o do Windows já vem sem essa pasta
    set(ORT_ROOT "${onnxruntime_SOURCE_DIR}")
    file(GLOB ORT_INNER LIST_DIRECTORIES true "${onnxruntime_SOURCE_DIR}/onnxruntime-*")
    if(ORT_INNER)
        list(GET ORT_INNER 0 ORT_ROOT)
    endif()
    set(ORT_INCLUDE "${ORT_ROOT}/include")
    set(ORT_LIBRARY "${ORT_ROOT}/lib/${ORT_LIBRARY_NAME}")
    if(NOT EXISTS "${ORT_LIBRARY}")
        message(FATAL_ERROR "ONNX Runtime não encontrado em ${ORT_LIBRARY}")
    endif()
endif()
if(WIN32)
    # a onnxruntime.dll usa o runtime do Visual C++; vai junto, ao lado do .exe
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
    include(InstallRequiredSystemLibraries)
    message(STATUS "Runtime do Visual C++ junto do app: ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}")
endif()

juce_add_gui_app(ClassicLive
    PRODUCT_NAME "Classic Live"
    COMPANY_NAME "Classic"
    BUNDLE_ID "com.classic.live"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
    DOCUMENT_EXTENSIONS classiclive
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "O Classic Live usa a entrada de áudio para tocar instrumentos e microfones com efeitos.")

set(CLASSIC_SOURCES Source/Engine.cpp Source/Host.cpp Source/Stems.cpp Source/BeatThis.cpp Source/Separator.cpp)
set(CLASSIC_DEFINITIONS
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=1
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1)
set(CLASSIC_LIBRARIES juce::juce_cryptography juce::juce_audio_utils juce::juce_audio_processors juce::juce_dsp
    juce::juce_recommended_config_flags)

target_sources(ClassicLive PRIVATE ${CLASSIC_SOURCES} Source/Main.cpp Source/MainComponent.cpp)
target_compile_definitions(ClassicLive PRIVATE ${CLASSIC_DEFINITIONS}
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:ClassicLive,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:ClassicLive,JUCE_VERSION>")
target_link_libraries(ClassicLive PRIVATE ${CLASSIC_LIBRARIES})

# copia o ONNX Runtime para dentro do app (Mac: Contents/Frameworks; Windows: ao lado do .exe)
function(classic_bundle_runtime target)
    if(NOT DEFINED ORT_LIBRARY)
        return()
    endif()
    target_include_directories(${target} SYSTEM PRIVATE "${ORT_INCLUDE}")
    if(APPLE AND target STREQUAL "ClassicLive")
        set(destination "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Frameworks")
        set(notices "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources")
    else()
        set(destination "$<TARGET_FILE_DIR:${target}>")
        set(notices "${destination}")
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${destination}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ORT_LIBRARY}" ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} "${destination}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ORT_ROOT}/LICENSE" "${notices}/onnxruntime-LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${notices}/LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${notices}/THIRD_PARTY_NOTICES.md")
endfunction()
classic_bundle_runtime(ClassicLive)

enable_testing()
juce_add_console_app(ClassicLiveTests)
target_sources(ClassicLiveTests PRIVATE ${CLASSIC_SOURCES} Tests/EngineTests.cpp)
target_compile_definitions(ClassicLiveTests PRIVATE ${CLASSIC_DEFINITIONS})
# só o teste usa o laço de mensagens manual
target_compile_definitions(ClassicLiveTests PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(ClassicLiveTests PRIVATE ${CLASSIC_LIBRARIES})
# o teste cria o motor e várias músicas na pilha do main; o 1 MB padrão do Windows não basta
if(MSVC)
    target_link_options(ClassicLiveTests PRIVATE /STACK:8388608)
endif()
classic_bundle_runtime(ClassicLiveTests)
add_test(NAME engine COMMAND ClassicLiveTests)
