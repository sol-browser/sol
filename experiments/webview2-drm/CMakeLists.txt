cmake_minimum_required(VERSION 3.25)
project(webview2_drm_probe LANGUAGES CXX)

# A throwaway experiment, not part of Sol's build: can the system's WebView2
# (Edge's engine) play the protected services Sol's ECS helper plays today?
# See docs/codecs.md, "WebView2 instead of the ECS helper".

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(WEBVIEW2_SDK "$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/1.0.4258.31/build/native"
    CACHE PATH "build/native folder of the Microsoft.Web.WebView2 NuGet package")
if(NOT EXISTS "${WEBVIEW2_SDK}/include/WebView2.h")
  message(FATAL_ERROR "WebView2 SDK not found at ${WEBVIEW2_SDK}; set -DWEBVIEW2_SDK=<package>/build/native")
endif()

add_executable(webview2_drm_probe WIN32 main.cpp)
target_compile_definitions(webview2_drm_probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(webview2_drm_probe PRIVATE /W4 /permissive- /utf-8)
target_include_directories(webview2_drm_probe PRIVATE "${WEBVIEW2_SDK}/include")
target_link_libraries(webview2_drm_probe PRIVATE "${WEBVIEW2_SDK}/x64/WebView2LoaderStatic.lib" shell32 ole32)
add_custom_command(TARGET webview2_drm_probe POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:webview2_drm_probe>/probe"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/report.html"
          "$<TARGET_FILE_DIR:webview2_drm_probe>/probe/report.html")
