set(CEF_TARGET sol)
SET_CEF_TARGET_OUT_DIR()
set(RED_RUNTIME_OUTPUT_DIR "" CACHE PATH "Optional isolated client runtime directory for local testing")
if(RED_RUNTIME_OUTPUT_DIR)
  set(CEF_TARGET_OUT_DIR "${RED_RUNTIME_OUTPUT_DIR}")
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CEF_TARGET_OUT_DIR}")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CEF_TARGET_OUT_DIR}")
endif()
ADD_LOGICAL_TARGET(libcef_lib "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")
add_library(workspace_store STATIC src/storage/tree_store.cpp src/storage/history_store.cpp src/storage/profile_deletion.cpp src/workspace/split_layout.cpp)
target_include_directories(workspace_store PUBLIC src)
target_link_libraries(workspace_store PUBLIC sqlite bcrypt)
target_compile_options(workspace_store PRIVATE /W4 /WX /utf-8)
target_compile_definitions(workspace_store PUBLIC _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
set_property(TARGET workspace_store PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Other browsers' profile formats (CEF-free so the parsers are unit-tested).
add_library(import_formats STATIC src/import/formats/json_lite.cpp src/import/formats/import_crypto.cpp
  src/import/formats/password_csv.cpp src/import/formats/chromium_profile.cpp src/import/formats/firefox_logins.cpp
  src/import/formats/import_tree.cpp src/import/formats/favicons.cpp src/import/formats/arc_sidebar.cpp
  src/import/formats/chromium_extensions.cpp)
target_link_libraries(import_formats PUBLIC workspace_store crypt32)
target_compile_options(import_formats PRIVATE /W4 /WX /utf-8)
set_property(TARGET import_formats PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Cloud-folder sync core (docs/sync.md): portable crypto (Monocypher), zstd,
# vault/device files, merging; OS code only in sync_platform_<os>.cpp and
# sync_passwords_<os>.cpp (Chromium's password store encryption is per OS).
add_library(sync_core STATIC src/sync/sync_crypto.cpp src/sync/sync_model.cpp src/sync/sync_folder.cpp src/sync/sync_tree.cpp src/sync/sync_pass.cpp
  src/sync/sync_platform_win.cpp src/sync/sync_passwords_win.cpp)
target_link_libraries(sync_core PUBLIC import_formats monocypher zstd PRIVATE bcrypt crypt32 advapi32)
target_compile_options(sync_core PRIVATE /W4 /WX /utf-8)
set_property(TARGET sync_core PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Developer tool: sync passes on a closed Sol profile (docs/sync.md). Not shipped.
add_executable(sol_sync src/sync/sol_sync_tool.cpp)
target_link_libraries(sol_sync PRIVATE sync_core)
target_compile_options(sol_sync PRIVATE /W4 /WX /utf-8)
set_target_properties(sol_sync PROPERTIES OUTPUT_NAME "sol-sync" MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Since CEF 151 the upstream Windows sandbox uses bootstrap.exe + a client DLL.
# Keep the upstream executable byte-for-byte and export RunWinMain from our DLL.
add_library(${CEF_TARGET} SHARED src/main_win.cpp src/app/state.cpp src/app/theme.cpp src/app/sync_service.cpp
  src/experiments/tab_probe.cpp src/windows/embedded_content.cpp src/windows/page_corners.cpp src/windows/page_notification.cpp
  src/windows/graphics_device.cpp
  src/windows/preload_guard.cpp)
target_sources(${CEF_TARGET} PRIVATE src/workspace/controller.cpp src/experiments/shell_capture.cpp)
target_sources(${CEF_TARGET} PRIVATE src/workspace/folder_removal.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/window_transfer.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/session.cpp src/app/ui_resources.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/background_start.cpp src/app/sol_app.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/browser_client.cpp src/app/shell_queries.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/page_zoom.cpp src/windows/main_window.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/browsing_profiles.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/content_blocker_bridge.cpp src/app/content_blocker_settings.cpp)
target_sources(${CEF_TARGET} PRIVATE src/workspace/profiles_controller.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/profiles_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/profile_settings_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/site_search_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/integrations/live_reader.cpp src/integrations/integration_previews.cpp src/integrations/recent_documents.cpp src/integrations/profile_cache.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/google_integrations_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/integration_live_check.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/auto_archive.cpp src/workspace/auto_archive_controller.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/link_peek_layout.cpp src/windows/link_peek_scene.cpp src/windows/auto_pip.cpp src/windows/video_pip_button.cpp src/windows/link_peek_close.cpp src/windows/link_peek_readiness.cpp src/workspace/link_peek_controller.cpp src/workspace/little_window_controller.cpp src/windows/background_host.cpp src/workspace/media_controller.cpp src/workspace/live_folder_controller.cpp src/workspace/live_folders.cpp src/integrations/github_pulls.cpp src/experiments/live_folders_probe.cpp src/workspace/tab_menu_actions.cpp src/integrations/protected_media_host.cpp src/integrations/protected_media_webview2.cpp src/windows/developer_mode.cpp src/integrations/protected_media_installer.cpp src/integrations/protected_media_layout.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/preferences.cpp src/app/updates.cpp src/app/windows_locale.cpp)
target_sources(${CEF_TARGET} PRIVATE src/app/release_notes.cpp src/app/widevine.cpp src/app/memory_report.cpp src/integrations/x_unread.cpp src/integrations/whatsapp_unread.cpp src/integrations/reddit_unread.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/tab_drag_preview.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/sidebar_shadow.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/extension_observation.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/popup_animation.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/popup_animation_host.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/organization_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/input_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/native_popup_probe.cpp src/experiments/menu_motion_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/navigation/shortcuts.cpp)
target_sources(${CEF_TARGET} PRIVATE src/navigation/shortcut_settings.cpp)
target_sources(${CEF_TARGET} PRIVATE src/navigation/search_suggestions.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/browsing_probe.cpp
  src/experiments/fullscreen_probe.cpp
  src/experiments/permissions_probe.cpp
  src/experiments/site_probe.cpp
  src/site/site_settings.cpp
  src/site/site_volume.cpp
  src/site/boost_store.cpp
  src/windows/boosts.cpp
  src/windows/boost_window.cpp
  src/windows/boost_library.cpp
  src/windows/update_window.cpp
  src/windows/page_capture.cpp
  src/windows/capture_window.cpp
  src/translation/page_translator.cpp
  src/translation/page_translation_model.cpp
  src/translation/model_catalog.cpp
  src/translation/model_store.cpp
  src/translation/translator_host.cpp
  src/windows/tab_thumbnails.cpp
  src/windows/image_scale.cpp
  src/windows/tab_switcher_strip.cpp
  src/windows/devtools_window.cpp
  src/windows/menu_popup.cpp
  src/windows/menu_accessibility.cpp
  src/windows/menu_drawing.cpp
  src/windows/page_menu.cpp
  src/history/history_service.cpp
  src/history/history_commands.cpp
  src/windows/main_menu.cpp
  src/renderer/audible_detector.cpp
  src/windows/window_placement.cpp
  src/downloads/downloads_page.cpp
  src/experiments/history_probe.cpp
  src/experiments/tab_actions_probe.cpp
  src/experiments/audible_probe.cpp
  src/experiments/reader_probe.cpp
  src/experiments/easel_probe.cpp
  src/experiments/watch_probe.cpp
  src/experiments/easel_board_probe.cpp
  src/reader/reader_mode.cpp
  src/easels/easel_store.cpp
  src/easels/easel_commands.cpp
  src/easels/easel_page.cpp
  src/easels/easel_live.cpp
  src/experiments/video_frames_probe.cpp
  src/experiments/web_audio_probe.cpp
  src/experiments/tab_volume_probe.cpp
  src/windows/page_animations.cpp
  src/experiments/downloads_page_probe.cpp
  src/experiments/extension_popup_probe.cpp
  src/experiments/protocols_probe.cpp
  src/experiments/close_motion_probe.cpp
  src/experiments/sidebar_peek_probe.cpp
  src/experiments/sidebar_perf_probe.cpp
  src/experiments/pip_probe.cpp
  src/experiments/split_probe.cpp
  src/experiments/capture_mute_probe.cpp
  src/experiments/theme_probe.cpp
  src/experiments/spaces_probe.cpp
  src/experiments/boost_probe.cpp
  src/experiments/menu_probe.cpp
  src/experiments/private_probe.cpp
  src/experiments/little_window_probe.cpp
  src/experiments/pin_probe.cpp
  src/experiments/ua_brand_probe.cpp
  src/experiments/link_headers_probe.cpp src/experiments/page_background_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/window_close.cpp)
# Window/taskbar icon PNGs generated from icons/logo_sol.svg (scripts/make_icons.py).
target_sources(${CEF_TARGET} PRIVATE resources/red.rc)
# Rebuild red.rc when a window icon image or file icon changes.
set_source_files_properties(resources/red.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/red-32.png;${CMAKE_CURRENT_SOURCE_DIR}/resources/red-48.png;${CMAKE_CURRENT_SOURCE_DIR}/resources/red-64.png;${CMAKE_CURRENT_SOURCE_DIR}/resources/file-pdf.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/file-html.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/file-svg.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/file-webp.ico")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(SOL_INTERFACE_CATALOGS "${CMAKE_SOURCE_DIR}/apps/browser-ui/src/locales")
foreach(locale en uk)
  set(catalog "${SOL_INTERFACE_CATALOGS}/${locale}.json")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${catalog}")
  file(READ "${catalog}" catalog_${locale})
endforeach()
set(interface_entries "settings.title" "native.settings.title" "history.title" "settings.section.downloads" "easel.title" "easel.list.title" "easel.added" "easel.addFailed")
string(JSON count LENGTH "${catalog_en}")
math(EXPR last "${count} - 1")
foreach(index RANGE ${last})
  string(JSON entry MEMBER "${catalog_en}" ${index})
  if(entry MATCHES "^native\\.(menu|sidebar|window|shortcut)\\.[A-Za-z0-9]+$" OR entry MATCHES "^command\\.([A-Za-z0-9]+\\.)?[A-Za-z0-9]+$")
    list(APPEND interface_entries "${entry}")
  endif()
endforeach()
set(interface_ids "")
set(interface_en "")
set(interface_uk "")
foreach(entry IN LISTS interface_entries)
  if(entry STREQUAL "settings.title")
    set(name SettingsTitle)
  elseif(entry STREQUAL "native.settings.title")
    set(name NativeSettingsTitle)
  elseif(NOT entry MATCHES "^native\\.")
    string(REPLACE "." ";" parts "${entry}")
    set(name "")
    foreach(part IN LISTS parts)
      string(SUBSTRING "${part}" 0 1 initial)
      string(SUBSTRING "${part}" 1 -1 rest)
      string(TOUPPER "${initial}" initial)
      string(APPEND name "${initial}${rest}")
    endforeach()
  else()
    string(REGEX REPLACE "^native\\.([a-z])([a-z]+)\\." "\\1;\\2;" parts "${entry}")
    list(POP_FRONT parts initial namespace suffix)
    string(TOUPPER "${initial}" initial)
    set(name "${initial}${namespace}${suffix}")
  endif()
  string(APPEND interface_ids "  ${name},\n")
  string(JSON english_text GET "${catalog_en}" "${entry}" defaultMessage)
  foreach(locale en uk)
    string(JSON text ERROR_VARIABLE error GET "${catalog_${locale}}" "${entry}" defaultMessage)
    if(NOT error STREQUAL "NOTFOUND")
      set(text "${english_text}")
    endif()
    string(REPLACE "\\" "\\\\" text "${text}")
    string(REPLACE "\"" "\\\"" text "${text}")
    string(REPLACE "\r" "\\r" text "${text}")
    string(REPLACE "\n" "\\n" text "${text}")
    string(REPLACE "\t" "\\t" text "${text}")
    string(APPEND interface_${locale} "  \"${text}\",\n")
  endforeach()
endforeach()
configure_file(src/app/interface_strings.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/interface_strings.h" @ONLY)
configure_file(src/app/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/red_version.h" @ONLY)
configure_file(resources/version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc" @ONLY)
target_sources(${CEF_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc")
target_include_directories(${CEF_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_sources(${CEF_TARGET} PRIVATE src/windows/command_bar.cpp src/windows/command_accessibility.cpp
  src/experiments/command_bar_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/navigation/command_model.cpp src/navigation/command_navigation.cpp)
target_link_libraries(${CEF_TARGET} PRIVATE normaliz)
target_sources(${CEF_TARGET} PRIVATE src/windows/split_view.cpp src/windows/split_overlay.cpp src/windows/top_bar_reveal.cpp src/windows/split_layout_preview.cpp)
target_sources(${CEF_TARGET} PRIVATE src/workspace/split_controller.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/settings_window.cpp src/windows/default_browser.cpp src/navigation/external_launch.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/sidebar_menu.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/devtools.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/devtools_dock.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/device_emulation.cpp)
target_sources(${CEF_TARGET} PRIVATE src/import/zen_reader.cpp src/import/browser_import.cpp src/import/cookie_writer.cpp src/import/password_sink.cpp)
target_link_libraries(${CEF_TARGET} PRIVATE comctl32 ole32 oleaut32 uuid)
target_sources(${CEF_TARGET} PRIVATE src/experiments/lifecycle_probe.cpp src/experiments/toolbar_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/extensions/profile_guard.cpp src/extensions/shell_reset.cpp src/windows/tab_history_menu.cpp src/app/web_profile_repair.cpp src/extensions/install_notice.cpp src/extensions/pinned_extensions.cpp src/extensions/extension_catalog.cpp src/windows/extension_popup.cpp src/windows/sidebar_peek.cpp
  src/windows/extensions_window.cpp src/windows/passwords_window.cpp src/site/site_data.cpp)
target_sources(${CEF_TARGET} PRIVATE src/downloads/download_manager.cpp src/downloads/download_icons.cpp src/downloads/screenshots.cpp src/windows/shell_image.cpp src/windows/panel_popup.cpp src/windows/share_sheet.cpp src/windows/welcome_music.cpp src/windows/welcome_window.cpp src/windows/browser_icons.cpp src/windows/window_icons.cpp src/windows/website_popup_host.cpp)
target_sources(${CEF_TARGET} PRIVATE src/integrations/protected_media_window.cpp src/integrations/protected_media_player.cpp)
target_link_libraries(${CEF_TARGET} PRIVATE runtimeobject velopack webview2 mfplay mfuuid)
target_include_directories(${CEF_TARGET} PRIVATE src)
SET_LIBRARY_TARGET_PROPERTIES(${CEF_TARGET})
target_compile_options(${CEF_TARGET} PRIVATE /W4 /utf-8)
target_sources(${CEF_TARGET} PRIVATE src/windows/page_transition.cpp src/windows/page_presentation.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/page_link_status.cpp src/windows/link_status.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/toolbar_hint.cpp src/windows/page_toolbar_hint.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/page_load_trace.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/platform_codecs_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/experiments/devtools_probe.cpp)
target_sources(${CEF_TARGET} PRIVATE src/windows/start_with_windows.cpp)
target_link_libraries(${CEF_TARGET} PRIVATE workspace_store import_formats sync_core libcef_dll_wrapper libcef_lib ${CEF_STANDARD_LIBS} advapi32 dwmapi dcomp d3d11 d2d1 dwrite dxgi dxguid windowscodecs oleacc)
COPY_SINGLE_FILE(${CEF_TARGET} "${CEF_BINARY_DIR}/bootstrap.exe" "${CEF_TARGET_OUT_DIR}/${CEF_TARGET}.exe")
# Velopack (app/updates.cpp) runs only in the browser process: delay-load it so
# sandboxed child processes, which load sol.dll too, never map it.
COPY_SINGLE_FILE(${CEF_TARGET} "${CMAKE_SOURCE_DIR}/third_party/velopack/velopack_libc_win_x64_msvc.dll"
                 "${CEF_TARGET_OUT_DIR}/velopack_libc.dll")  # its import library names velopack_libc.dll
# The first-run intro's music beside sol.exe (windows/welcome_music.cpp). The user
# cleared this track for release on 2026-12-01; the older Suno track stays out.
COPY_SINGLE_FILE(${CEF_TARGET} "${CMAKE_SOURCE_DIR}/assets/welcome.mp3" "${CEF_TARGET_OUT_DIR}/welcome.mp3")
target_link_options(${CEF_TARGET} PRIVATE /DELAYLOAD:velopack_libc.dll /DELAYLOAD:MFPlay.dll)
# Velopack's C++ wrapper reports errors as exceptions; CEF builds without them.
set_source_files_properties(src/app/updates.cpp PROPERTIES COMPILE_OPTIONS "/EHsc;/U_HAS_EXCEPTIONS;/D_HAS_EXCEPTIONS=1")
# Every Red process (renderers included) starts from this executable, and its
# main thread gets the stack the image asks for. CEF's bootstrap asks for 1 MB;
# chrome.exe and msedge.exe ask for 8 MB because Blink recurses deeply on deep
# DOM trees. With 1 MB a renderer overflowed its stack on a page nested 400
# levels deep, and the DevTools element picker over heavy pages crashed the
# frontend renderer (docs/devtools.md).
get_filename_component(RED_LINKER_DIR "${CMAKE_LINKER}" DIRECTORY)
find_program(RED_EDITBIN editbin HINTS "${RED_LINKER_DIR}" REQUIRED)
add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
  COMMAND "${RED_EDITBIN}" /NOLOGO /STACK:0x800000 "${CEF_TARGET_OUT_DIR}/${CEF_TARGET}.exe"
  VERBATIM)
COPY_FILES(${CEF_TARGET} "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
COPY_FILES(${CEF_TARGET} "${CEF_RESOURCE_FILES}" "${CEF_RESOURCE_DIR}" "${CEF_TARGET_OUT_DIR}")
add_custom_target(browser_ui_assets ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${CMAKE_SOURCE_DIR}/apps/browser-ui/dist" "${CEF_TARGET_OUT_DIR}/ui"
  COMMENT "Staging built browser UI"
  VERBATIM)
add_dependencies(${CEF_TARGET} browser_ui_assets)
# On-device page translation engine (scripts/fetch_translation_engine.py, docs/page-translation.md).
add_custom_target(translation_engine_assets ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${CMAKE_SOURCE_DIR}/third_party/translation-engine" "${CEF_TARGET_OUT_DIR}/translator"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${CMAKE_SOURCE_DIR}/apps/desktop/translator" "${CEF_TARGET_OUT_DIR}/translator"
  COMMENT "Staging the translation engine"
  VERBATIM)
add_dependencies(${CEF_TARGET} translation_engine_assets)
# uBlock Origin, which the engine loads as a component extension
# (scripts/fetch_ublock.py, docs/ublock-origin.md). Replaced whole, so an
# update never leaves files from the previous version behind.
add_custom_target(content_blocker_assets ALL
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CEF_TARGET_OUT_DIR}/extensions/ublock"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${CMAKE_SOURCE_DIR}/third_party/ublock" "${CEF_TARGET_OUT_DIR}/extensions/ublock"
  COMMAND "${CMAKE_COMMAND}" -E rm -f "${CEF_TARGET_OUT_DIR}/extensions/ublock/.archive-sha256"
  COMMENT "Staging uBlock Origin"
  VERBATIM)
add_dependencies(${CEF_TARGET} content_blocker_assets)
# sol-tray.exe: the tray icon and Ctrl+Alt+N while no Sol window is open, without CEF
# (src/tray/sol_tray.cpp, docs/little-sol.md). Next to sol.exe, so packages carry it.
add_executable(sol_tray WIN32 src/tray/sol_tray.cpp)
target_include_directories(sol_tray PRIVATE src)
target_compile_definitions(sol_tray PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(sol_tray PRIVATE /W4 /WX /utf-8 /permissive-)
target_link_libraries(sol_tray PRIVATE user32 gdi32 gdiplus shell32 dwmapi shcore winhttp)
set_target_properties(sol_tray PROPERTIES OUTPUT_NAME "sol-tray" RUNTIME_OUTPUT_DIRECTORY "${CEF_TARGET_OUT_DIR}"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_dependencies(${CEF_TARGET} sol_tray)
SET_LPAC_ACLS(${CEF_TARGET})

add_executable(trust_policy_test "${CMAKE_SOURCE_DIR}/tests/native/trust_policy_test.cpp")
target_include_directories(trust_policy_test PRIVATE src)
target_compile_options(trust_policy_test PRIVATE /W4 /WX)
add_test(NAME trust_policy COMMAND trust_policy_test)
add_executable(trusted_sites_test "${CMAKE_SOURCE_DIR}/tests/native/trusted_sites_test.cpp")
target_include_directories(trusted_sites_test PRIVATE src)
target_compile_options(trusted_sites_test PRIVATE /W4 /WX /EHsc)
add_test(NAME trusted_sites COMMAND trusted_sites_test)

add_executable(page_translation_test "${CMAKE_SOURCE_DIR}/tests/native/page_translation_test.cpp" src/translation/page_translation_model.cpp src/translation/model_catalog.cpp)
target_include_directories(page_translation_test PRIVATE src)
target_compile_options(page_translation_test PRIVATE /W4 /WX /EHsc)
add_test(NAME page_translation COMMAND page_translation_test)

add_executable(windows_locale_test "${CMAKE_SOURCE_DIR}/tests/native/windows_locale_test.cpp" src/app/windows_locale.cpp)
target_include_directories(windows_locale_test PRIVATE src)
target_compile_options(windows_locale_test PRIVATE /W4 /WX /EHsc)
add_test(NAME windows_locale COMMAND windows_locale_test)

add_executable(web_url_test "${CMAKE_SOURCE_DIR}/tests/native/web_url_test.cpp")
target_include_directories(web_url_test PRIVATE src)
target_compile_options(web_url_test PRIVATE /W4 /WX /EHsc)
add_test(NAME web_url COMMAND web_url_test)

add_executable(link_redirect_test "${CMAKE_SOURCE_DIR}/tests/native/link_redirect_test.cpp")
target_include_directories(link_redirect_test PRIVATE src)
target_compile_options(link_redirect_test PRIVATE /W4 /WX /EHsc)
add_test(NAME link_redirect COMMAND link_redirect_test)

add_executable(tray_input_test "${CMAKE_SOURCE_DIR}/tests/native/tray_input_test.cpp")
target_include_directories(tray_input_test PRIVATE src)
target_compile_definitions(tray_input_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(tray_input_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME tray_input COMMAND tray_input_test)
add_executable(command_edit_scale_test "${CMAKE_SOURCE_DIR}/tests/native/command_edit_scale_test.cpp")
target_include_directories(command_edit_scale_test PRIVATE src)
target_compile_definitions(command_edit_scale_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(command_edit_scale_test PRIVATE /W4 /WX /EHsc /utf-8)
target_link_libraries(command_edit_scale_test PRIVATE user32 gdi32)
add_test(NAME command_edit_scale COMMAND command_edit_scale_test)

add_executable(start_with_windows_test "${CMAKE_SOURCE_DIR}/tests/native/start_with_windows_test.cpp")
target_include_directories(start_with_windows_test PRIVATE src)
target_compile_options(start_with_windows_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME start_with_windows COMMAND start_with_windows_test)
add_executable(url_clean_test "${CMAKE_SOURCE_DIR}/tests/native/url_clean_test.cpp")
target_include_directories(url_clean_test PRIVATE src)
target_compile_options(url_clean_test PRIVATE /W4 /WX /EHsc)
add_test(NAME url_clean COMMAND url_clean_test)
add_executable(link_formats_test "${CMAKE_SOURCE_DIR}/tests/native/link_formats_test.cpp")
target_include_directories(link_formats_test PRIVATE src)
target_compile_options(link_formats_test PRIVATE /W4 /WX /EHsc)
add_test(NAME link_formats COMMAND link_formats_test)

add_executable(default_browser_rules_test "${CMAKE_SOURCE_DIR}/tests/native/default_browser_rules_test.cpp")
target_include_directories(default_browser_rules_test PRIVATE src)
target_compile_definitions(default_browser_rules_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(default_browser_rules_test PRIVATE /W4 /WX /EHsc /utf-8)
target_link_libraries(default_browser_rules_test PRIVATE shell32 user32)
add_dependencies(default_browser_rules_test ${CEF_TARGET})
add_test(NAME default_browser_rules COMMAND default_browser_rules_test "$<TARGET_FILE:${CEF_TARGET}>")

add_executable(protected_media_layout_test "${CMAKE_SOURCE_DIR}/tests/native/protected_media_layout_test.cpp" src/integrations/protected_media_layout.cpp)
target_include_directories(protected_media_layout_test PRIVATE src)
target_compile_definitions(protected_media_layout_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(protected_media_layout_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME protected_media_layout COMMAND protected_media_layout_test)

add_executable(development_page_test "${CMAKE_SOURCE_DIR}/tests/native/development_page_test.cpp")
target_include_directories(development_page_test PRIVATE src)
target_compile_options(development_page_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME development_page COMMAND development_page_test)

add_executable(recent_cycle_test "${CMAKE_SOURCE_DIR}/tests/native/recent_cycle_test.cpp")
target_include_directories(recent_cycle_test PRIVATE src)
target_compile_options(recent_cycle_test PRIVATE /W4 /WX /EHsc)
add_test(NAME recent_cycle COMMAND recent_cycle_test)

add_executable(media_track_test "${CMAKE_SOURCE_DIR}/tests/native/media_track_test.cpp")
target_include_directories(media_track_test PRIVATE src)
target_compile_options(media_track_test PRIVATE /W4 /WX /EHsc)
add_test(NAME media_track COMMAND media_track_test)

add_executable(live_folders_test "${CMAKE_SOURCE_DIR}/tests/native/live_folders_test.cpp" src/workspace/live_folders.cpp src/import/formats/json_lite.cpp)
target_include_directories(live_folders_test PRIVATE src)
target_compile_options(live_folders_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME live_folders COMMAND live_folders_test)

add_executable(menu_model_test "${CMAKE_SOURCE_DIR}/tests/native/menu_model_test.cpp")
target_include_directories(menu_model_test PRIVATE src)
target_compile_options(menu_model_test PRIVATE /W4 /WX /EHsc)
add_test(NAME menu_model COMMAND menu_model_test)

add_executable(shell_reset_test "${CMAKE_SOURCE_DIR}/tests/native/shell_reset_test.cpp" src/extensions/shell_reset.cpp src/app/web_profile_repair.cpp)
target_include_directories(shell_reset_test PRIVATE src)
target_link_libraries(shell_reset_test PRIVATE sqlite)
target_compile_options(shell_reset_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME shell_reset COMMAND shell_reset_test)

add_executable(profile_location_test "${CMAKE_SOURCE_DIR}/tests/native/profile_location_test.cpp")
target_include_directories(profile_location_test PRIVATE src)
target_compile_options(profile_location_test PRIVATE /W4 /WX /EHsc)
add_test(NAME profile_location COMMAND profile_location_test)

add_executable(boost_store_test "${CMAKE_SOURCE_DIR}/tests/native/boost_store_test.cpp" src/site/boost_store.cpp)
target_include_directories(boost_store_test PRIVATE src)
target_compile_options(boost_store_test PRIVATE /W4 /WX)
add_test(NAME boost_store COMMAND boost_store_test)

add_executable(easel_store_test "${CMAKE_SOURCE_DIR}/tests/native/easel_store_test.cpp" src/easels/easel_store.cpp)
target_link_libraries(easel_store_test PRIVATE import_formats bcrypt)
target_compile_options(easel_store_test PRIVATE /W4 /WX /utf-8)
set_property(TARGET easel_store_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME easel_store COMMAND easel_store_test)

add_executable(favicon_cache_test "${CMAKE_SOURCE_DIR}/tests/native/favicon_cache_test.cpp")
target_include_directories(favicon_cache_test PRIVATE src)
target_compile_options(favicon_cache_test PRIVATE /W4 /WX)
add_test(NAME favicon_cache COMMAND favicon_cache_test)
add_executable(reader_page_test "${CMAKE_SOURCE_DIR}/tests/native/reader_page_test.cpp")
target_include_directories(reader_page_test PRIVATE src)
target_compile_options(reader_page_test PRIVATE /W4 /WX)
add_test(NAME reader_page COMMAND reader_page_test)
add_executable(device_model_test "${CMAKE_SOURCE_DIR}/tests/native/device_model_test.cpp")
target_include_directories(device_model_test PRIVATE src)
target_compile_options(device_model_test PRIVATE /W4 /WX)
add_test(NAME device_model COMMAND device_model_test)
add_executable(page_zoom_test "${CMAKE_SOURCE_DIR}/tests/native/page_zoom_test.cpp")
target_include_directories(page_zoom_test PRIVATE src)
target_compile_options(page_zoom_test PRIVATE /W4 /WX)
add_test(NAME page_zoom COMMAND page_zoom_test)
add_executable(menu_placement_test "${CMAKE_SOURCE_DIR}/tests/native/menu_placement_test.cpp")
target_include_directories(menu_placement_test PRIVATE src)
target_compile_options(menu_placement_test PRIVATE /W4 /WX)
add_test(NAME menu_placement COMMAND menu_placement_test)
add_executable(window_placement_test "${CMAKE_SOURCE_DIR}/tests/native/window_placement_test.cpp")
target_include_directories(window_placement_test PRIVATE src "${CEF_ROOT}")
target_compile_options(window_placement_test PRIVATE /W4 /WX)
target_compile_definitions(window_placement_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME window_placement COMMAND window_placement_test)

add_executable(workspace_store_test "${CMAKE_SOURCE_DIR}/tests/native/workspace_store_test.cpp")
target_link_libraries(workspace_store_test PRIVATE workspace_store)
target_compile_options(workspace_store_test PRIVATE /W4 /WX /utf-8)
set_property(TARGET workspace_store_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME workspace_store COMMAND workspace_store_test)
add_executable(split_layout_test "${CMAKE_SOURCE_DIR}/tests/native/split_layout_test.cpp")
target_link_libraries(split_layout_test PRIVATE workspace_store)
target_compile_options(split_layout_test PRIVATE /W4 /WX /utf-8)
set_property(TARGET split_layout_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME split_layout COMMAND split_layout_test)
add_executable(folder_removal_test "${CMAKE_SOURCE_DIR}/tests/native/folder_removal_test.cpp")
target_link_libraries(folder_removal_test PRIVATE workspace_store)
target_compile_options(folder_removal_test PRIVATE /W4 /WX /utf-8)
set_property(TARGET folder_removal_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME folder_removal COMMAND folder_removal_test)
add_executable(history_store_test "${CMAKE_SOURCE_DIR}/tests/native/history_store_test.cpp")
target_link_libraries(history_store_test PRIVATE workspace_store)
target_compile_options(history_store_test PRIVATE /W4 /WX /utf-8)
set_property(TARGET history_store_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME history_store COMMAND history_store_test)
add_executable(browser_import_test "${CMAKE_SOURCE_DIR}/tests/native/browser_import_test.cpp")
target_link_libraries(browser_import_test PRIVATE import_formats)
target_compile_options(browser_import_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(browser_import_test PRIVATE "RED_IMPORT_FIXTURES=L\"${CMAKE_SOURCE_DIR}/tests/fixtures/import\"")
set_property(TARGET browser_import_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME browser_import COMMAND browser_import_test)
add_executable(sync_test "${CMAKE_SOURCE_DIR}/tests/native/sync_test.cpp")
target_link_libraries(sync_test PRIVATE sync_core crypt32)
target_compile_options(sync_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(sync_test PRIVATE "RED_SYNC_FIXTURES=L\"${CMAKE_SOURCE_DIR}/tests/fixtures/import\"")
set_property(TARGET sync_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_test(NAME sync COMMAND sync_test)
add_executable(navigation_test "${CMAKE_SOURCE_DIR}/tests/native/navigation_test.cpp" src/workspace/split_layout.cpp)
target_include_directories(navigation_test PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(navigation_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(navigation_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME navigation COMMAND navigation_test)
add_library(command_model_test SHARED "${CMAKE_SOURCE_DIR}/tests/native/command_model_test.cpp"
  src/navigation/command_model.cpp src/navigation/command_navigation.cpp)
target_include_directories(command_model_test PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(command_model_test SYSTEM PRIVATE "${CEF_ROOT}")
target_compile_options(command_model_test PRIVATE /W4 /utf-8)
target_compile_definitions(command_model_test PRIVATE ${CEF_COMPILER_DEFINES} WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(command_model_test PRIVATE libcef_dll_wrapper libcef_lib normaliz)
set_target_properties(command_model_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CEF_TARGET_OUT_DIR}"
  OUTPUT_NAME "sol.command_model_test"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
COPY_SINGLE_FILE(command_model_test "${CEF_BINARY_DIR}/bootstrapc.exe" "${CEF_TARGET_OUT_DIR}/sol.command_model_test.exe")
add_test(NAME command_model COMMAND "${CEF_TARGET_OUT_DIR}/sol.command_model_test.exe" "${CMAKE_SOURCE_DIR}/tests/native/command_model_cases.json")
add_executable(close_sequence_test "${CMAKE_SOURCE_DIR}/tests/native/close_sequence_test.cpp")
target_include_directories(close_sequence_test PRIVATE src)
target_compile_options(close_sequence_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(close_sequence_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME close_sequence COMMAND close_sequence_test)
add_executable(download_names_test "${CMAKE_SOURCE_DIR}/tests/native/download_names_test.cpp")
target_include_directories(download_names_test PRIVATE src)
target_compile_options(download_names_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(download_names_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME download_names COMMAND download_names_test)
add_executable(download_icons_test "${CMAKE_SOURCE_DIR}/tests/native/download_icons_test.cpp" src/windows/shell_image.cpp)
target_include_directories(download_icons_test PRIVATE src)
target_compile_options(download_icons_test PRIVATE /W4 /WX /utf-8)
target_compile_definitions(download_icons_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(download_icons_test PRIVATE ole32 shell32 windowscodecs comctl32 uuid)
add_test(NAME download_icons COMMAND download_icons_test)
add_executable(sidebar_menu_test "${CMAKE_SOURCE_DIR}/tests/native/sidebar_menu_test.cpp")
target_include_directories(sidebar_menu_test PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_options(sidebar_menu_test PRIVATE /W4 /WX /EHsc /utf-8)
add_test(NAME sidebar_menu COMMAND sidebar_menu_test)
add_executable(extension_manifest_test "${CMAKE_SOURCE_DIR}/tests/native/extension_manifest_test.cpp")
target_include_directories(extension_manifest_test PRIVATE src)
target_compile_options(extension_manifest_test PRIVATE /W4 /WX /EHsc)
add_test(NAME extension_manifest COMMAND extension_manifest_test)
add_executable(site_data_test "${CMAKE_SOURCE_DIR}/tests/native/site_data_test.cpp")
target_include_directories(site_data_test PRIVATE src)
target_compile_options(site_data_test PRIVATE /W4 /WX /EHsc)
add_test(NAME site_data COMMAND site_data_test)
add_executable(theme_test "${CMAKE_SOURCE_DIR}/tests/native/theme_test.cpp" src/app/theme.cpp)
target_include_directories(theme_test PRIVATE src)
target_compile_options(theme_test PRIVATE /W4 /WX /EHsc)
target_link_libraries(theme_test PRIVATE advapi32)
add_test(NAME theme COMMAND theme_test)
add_executable(link_status_text_test "${CMAKE_SOURCE_DIR}/tests/native/link_status_text_test.cpp")
target_include_directories(link_status_text_test PRIVATE src)
target_compile_options(link_status_text_test PRIVATE /W4 /WX /utf-8 /EHsc)
add_test(NAME link_status_text COMMAND link_status_text_test)
add_executable(toolbar_hint_test "${CMAKE_SOURCE_DIR}/tests/native/toolbar_hint_test.cpp")
target_include_directories(toolbar_hint_test PRIVATE src)
target_compile_options(toolbar_hint_test PRIVATE /W4 /WX /utf-8 /EHsc)
add_test(NAME toolbar_hint COMMAND toolbar_hint_test)
add_executable(toolbar_hint_render_test "${CMAKE_SOURCE_DIR}/tests/native/toolbar_hint_render_test.cpp"
  src/windows/page_toolbar_hint.cpp src/windows/page_corners.cpp src/windows/graphics_device.cpp
  src/windows/sidebar_shadow.cpp src/windows/link_peek_scene.cpp src/app/theme.cpp)
target_include_directories(toolbar_hint_render_test PRIVATE src)
target_compile_definitions(toolbar_hint_render_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(toolbar_hint_render_test PRIVATE /utf-8 /EHsc)
target_link_libraries(toolbar_hint_render_test PRIVATE advapi32 dwmapi dcomp d3d11 d2d1 dwrite dxgi dxguid windowscodecs)
add_test(NAME toolbar_hint_render COMMAND toolbar_hint_render_test)
set_tests_properties(toolbar_hint_render PROPERTIES SKIP_RETURN_CODE 77)

target_sources(${CEF_TARGET} PRIVATE src/experiments/passwords_probe.cpp)

target_sources(${CEF_TARGET} PRIVATE src/windows/browser_dialogs.cpp)

target_sources(${CEF_TARGET} PRIVATE src/windows/sidebar_actions.cpp)

target_sources(${CEF_TARGET} PRIVATE src/windows/utility_window.cpp src/experiments/utility_windows_probe.cpp)

add_executable(release_notes_test "${CMAKE_SOURCE_DIR}/tests/native/release_notes_test.cpp" src/app/release_notes.cpp)
target_include_directories(release_notes_test PRIVATE src)
target_compile_options(release_notes_test PRIVATE /W4 /WX /EHsc)
add_test(NAME release_notes COMMAND release_notes_test)

add_executable(website_popup_test "${CMAKE_SOURCE_DIR}/tests/native/website_popup_test.cpp")
target_include_directories(website_popup_test PRIVATE src "${CEF_ROOT}")
target_compile_options(website_popup_test PRIVATE /W4 /WX)
target_compile_definitions(website_popup_test PRIVATE _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME website_popup COMMAND website_popup_test)
