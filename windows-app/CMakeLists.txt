cmake_minimum_required(VERSION 3.25)
project(CineLens VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(FFMPEG_ROOT "D:/dev/ffmpeg" CACHE PATH "FFmpeg shared developer package (include/, lib/, bin/)")
option(CINELENS_BUILD_APP "Build the CineLens editor (needs Qt 6)" ON)

if(MSVC)
    add_compile_options(/utf-8 /permissive- /W3 /Zc:__cplusplus)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

# ---- FFmpeg
add_library(ffmpeg INTERFACE)
target_include_directories(ffmpeg INTERFACE "${FFMPEG_ROOT}/include")
target_link_directories(ffmpeg INTERFACE "${FFMPEG_ROOT}/lib")
target_link_libraries(ffmpeg INTERFACE avformat avcodec avfilter avutil swscale swresample)
file(GLOB FFMPEG_DLLS "${FFMPEG_ROOT}/bin/*.dll")

# ---- engine: decoding, timeline model, colour pipeline, export (no UI)
add_library(cinelens_engine STATIC
    src/engine/AudioMixer.cpp
    src/engine/Captions.cpp
    src/engine/ColorPipeline.cpp
    src/engine/Curves.cpp
    src/engine/Editing.cpp
    src/engine/Equalizer.cpp
    src/engine/Limiter.cpp
    src/engine/OpticalFlow.cpp
    src/engine/Parallel.cpp
    src/engine/LinearLight.cpp
    src/engine/Stabilizer.cpp
    src/engine/Reframe.cpp
    src/engine/PointTracker.cpp
    src/engine/HdrConvert.cpp
    src/engine/NoiseReduction.cpp
    src/engine/Exporter.cpp
    src/engine/HardwareDevice.cpp
    src/engine/Loudness.cpp
    src/engine/Lut.cpp
    src/engine/MediaProbe.cpp
    src/engine/Model.cpp
    src/engine/Proxy.cpp
    src/engine/Readers.cpp
    src/engine/Renderer.cpp
    src/engine/Scopes.cpp
    src/engine/Time.cpp
)
target_include_directories(cinelens_engine PUBLIC src)
target_link_libraries(cinelens_engine PUBLIC ffmpeg)

function(cinelens_copy_ffmpeg target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} $<TARGET_FILE_DIR:${target}>
        VERBATIM)
endfunction()

# ---- engine self-test
add_executable(cinelens_selftest src/tests/selftest.cpp)
target_link_libraries(cinelens_selftest PRIVATE cinelens_engine)
cinelens_copy_ffmpeg(cinelens_selftest)

add_executable(cinelens_realtest src/tests/realtest.cpp)
target_link_libraries(cinelens_realtest PRIVATE cinelens_engine)
cinelens_copy_ffmpeg(cinelens_realtest)

add_executable(cinelens_previewbench src/tests/previewbench.cpp)
target_link_libraries(cinelens_previewbench PRIVATE cinelens_engine)
cinelens_copy_ffmpeg(cinelens_previewbench)

# ---- editor
if(CINELENS_BUILD_APP)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets OpenGL)
    qt_standard_project_setup()

    # ---- GPU preview (OpenGL compositor) and its comparison test against the CPU preview
    add_library(cinelens_gpu STATIC src/gpu/GpuPreview.cpp)
    target_include_directories(cinelens_gpu PUBLIC src)
    target_link_libraries(cinelens_gpu PUBLIC cinelens_engine Qt6::Gui Qt6::OpenGL)

    add_executable(cinelens_gputest src/tests/gputest.cpp)
    target_link_libraries(cinelens_gputest PRIVATE cinelens_gpu Qt6::Gui)
    cinelens_copy_ffmpeg(cinelens_gputest)

    qt_add_executable(CineLens WIN32
        src/app/main.cpp
        src/app/AudioMeter.cpp
        src/app/AudioOutput.cpp
        src/app/ClipInspector.cpp
        src/app/CurveEditor.cpp
        src/app/EqEditor.cpp
        src/app/MediaInfoPanel.cpp
        src/app/ExportDialog.cpp
        src/app/Icons.cpp
        src/app/ScopesWidget.cpp
        src/app/MainWindow.cpp
        src/app/MediaBin.cpp
        src/app/NewProjectDialog.cpp
        src/app/PlaybackEngine.cpp
        src/app/ProjectFile.cpp
        src/app/SpeedDialog.cpp
        src/app/Theme.cpp
        src/app/TimelineWidget.cpp
        src/app/TitleRenderer.cpp
        src/app/ViewerWidget.cpp
        src/app/WaveformCache.cpp
        resources/cinelens.rc
    )
    target_compile_definitions(CineLens PRIVATE CINELENS_VERSION="${PROJECT_VERSION}")
    target_include_directories(CineLens PRIVATE src third_party/miniaudio)
    target_link_libraries(CineLens PRIVATE cinelens_engine cinelens_gpu Qt6::Widgets)
    cinelens_copy_ffmpeg(CineLens)

    get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qtbin "${_qmake}" DIRECTORY)
    find_program(WINDEPLOYQT windeployqt HINTS "${_qtbin}")
    if(WINDEPLOYQT)
        add_custom_command(TARGET CineLens POST_BUILD
            COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
                    --no-compiler-runtime $<TARGET_FILE:CineLens>
            VERBATIM)
    endif()
endif()
