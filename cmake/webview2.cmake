# Microsoft WebView2 SDK for protected tabs (integrations/protected_media_webview2.cpp,
# docs/codecs.md "WebView2 instead of the ECS helper"). Headers and the static loader only.
file(READ "${CMAKE_SOURCE_DIR}/cmake/webview2.lock.json" WEBVIEW2_LOCK)
string(JSON WEBVIEW2_EXPECTED_HASH GET "${WEBVIEW2_LOCK}" sha256)
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/third_party/webview2/.archive-sha256")
  message(FATAL_ERROR "Run python scripts/fetch_webview2_sdk.py")
endif()
file(READ "${CMAKE_SOURCE_DIR}/third_party/webview2/.archive-sha256" WEBVIEW2_EXTRACTED_HASH)
string(STRIP "${WEBVIEW2_EXTRACTED_HASH}" WEBVIEW2_EXTRACTED_HASH)
if(NOT WEBVIEW2_EXTRACTED_HASH STREQUAL WEBVIEW2_EXPECTED_HASH)
  message(FATAL_ERROR "WebView2 SDK lock mismatch")
endif()
add_library(webview2 STATIC IMPORTED)
set_target_properties(webview2 PROPERTIES
  IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/third_party/webview2/x64/WebView2LoaderStatic.lib"
  INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/third_party/webview2/include")
