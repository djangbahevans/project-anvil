find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(anvil_core_tests
  core/capture_scopes_test.cpp
  core/char_class_test.cpp
  core/color_theme_test.cpp
  core/diagnostic_marks_test.cpp
  core/diagnostics_test.cpp
  core/document_model_test.cpp
  core/document_test.cpp
  core/drag_scroll_test.cpp
  core/editing_test.cpp
  core/editor_settings_test.cpp
  core/zoom_test.cpp
  core/file_name_order_test.cpp
  core/file_tree_test.cpp
  core/fuzzy_test.cpp
  core/fuzzy_score_test.cpp
  core/suggestion_filter_test.cpp
  core/auto_closing_test.cpp
  core/brackets_test.cpp
  core/links_test.cpp
  core/highlights_test.cpp
  core/indent_guides_test.cpp
  core/input_history_test.cpp
  core/save_participants_test.cpp
  core/markdown_test.cpp
  core/words_test.cpp
  core/snippet_session_test.cpp
  core/snippet_test.cpp
  core/syntax_context_test.cpp
  core/glob_test.cpp
  core/go_to_line_test.cpp
  core/highlight_worker_test.cpp
  core/language_comments_test.cpp
  core/language_indentation_test.cpp
  core/language_pairs_test.cpp
  core/language_features_test.cpp
  core/language_registry_test.cpp
  core/language_selector_test.cpp
  core/live_highlighter_test.cpp
  core/jsonc_edit_model_test.cpp
  core/jsonc_edit_test.cpp
  core/jsonc_test.cpp
  core/key_chord_test.cpp
  core/comment_commands_test.cpp
  core/edit_commands_test.cpp
  core/indent_rules_test.cpp
  core/indentation_test.cpp
  core/line_commands_test.cpp
  core/line_operations_test.cpp
  core/multi_cursor_test.cpp
  core/key_dispatcher_test.cpp
  core/keybindings_test.cpp
  core/search_test.cpp
  core/theme_resources_test.cpp
  core/selection_test.cpp
  core/smart_select_test.cpp
  core/settings_test.cpp
  core/text_buffer_test.cpp
  core/text_file_test.cpp
  core/text_model_test.cpp
  core/text_test.cpp
  core/tree_sitter_highlighter_test.cpp
  core/token_theme_test.cpp
  core/uri_test.cpp
  core/utf_test.cpp
  core/when_expression_test.cpp
  core/whitespace_test.cpp
  core/untitled_title_test.cpp
  core/visible_column_test.cpp
  core/wheel_scroll_test.cpp
  core/smooth_scroll_test.cpp
  core/line_breaks_test.cpp
  core/row_map_test.cpp
  core/row_motion_test.cpp
  core/workspace_test.cpp
)
target_link_libraries(anvil_core_tests PRIVATE anvil::core GTest::gtest_main anvil_compile_options)
target_include_directories(anvil_core_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_compile_definitions(anvil_core_tests PRIVATE ANVIL_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/core/data"
  ANVIL_VSCODE_DIR="${CMAKE_SOURCE_DIR}/.deps/vscode"
  ANVIL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(anvil_core_tests)

if(UNIX)
  set(ANVIL_PLATFORM_TEST_SOURCES platform/process_posix_test.cpp platform/local_socket_posix_test.cpp)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND ANVIL_PLATFORM_TEST_SOURCES platform/paths_linux_test.cpp platform/file_watcher_linux_test.cpp)
  endif()
  list(APPEND ANVIL_PLATFORM_TEST_SOURCES platform/editor_defaults_test.cpp platform/file_system_test.cpp platform/file_test.cpp
       platform/working_directory_test.cpp)
  add_executable(anvil_platform_tests ${ANVIL_PLATFORM_TEST_SOURCES})
  target_link_libraries(anvil_platform_tests
    PRIVATE anvil::platform GTest::gtest_main anvil_compile_options)
  gtest_discover_tests(anvil_platform_tests)
endif()

if(UNIX)
  add_executable(anvil_search_tests search/ripgrep_test.cpp)
  target_link_libraries(anvil_search_tests PRIVATE anvil::search GTest::gtest_main anvil_compile_options)
  # The directory of the ripgrep that the VS Code checkout carries for this machine.
  string(TOLOWER "${CMAKE_SYSTEM_NAME}" anvil_target_os)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(anvil_target_arch arm64)
  else()
    set(anvil_target_arch x64)
  endif()
  target_compile_definitions(anvil_search_tests PRIVATE
    ANVIL_VSCODE_DIR="${CMAKE_SOURCE_DIR}/.deps/vscode"
    ANVIL_TARGET="${anvil_target_os}-${anvil_target_arch}")
  gtest_discover_tests(anvil_search_tests)
endif()

add_executable(anvil_exthost_tests
  exthost/binary_arguments_test.cpp
  exthost/activation_service_test.cpp
  exthost/commands_service_test.cpp
  exthost/configuration_service_test.cpp
  exthost/contributions_test.cpp
  exthost/diagnostics_service_test.cpp
  exthost/documents_service_test.cpp
  exthost/extension_completion_provider_test.cpp
  exthost/extension_hover_provider_test.cpp
  exthost/extension_definition_provider_test.cpp
  exthost/extension_document_symbol_provider_test.cpp
  exthost/file_event_service_test.cpp
  exthost/file_system_providers_test.cpp
  exthost/file_system_service_test.cpp
  exthost/workspace_service_test.cpp
  exthost/frame_test.cpp
  exthost/init_data_test.cpp
  exthost/language_features_service_test.cpp
  exthost/logging_service_test.cpp
  exthost/replay_test.cpp
  exthost/request_router_test.cpp
  exthost/rpc_message_test.cpp
  exthost/session_logs_test.cpp
  exthost/session_test.cpp
  exthost/vscode_types_test.cpp
)
find_package(nlohmann_json REQUIRED)
target_link_libraries(anvil_exthost_tests PRIVATE nlohmann_json::nlohmann_json)
target_link_libraries(anvil_exthost_tests PRIVATE anvil::exthost GTest::gtest_main anvil_compile_options)
target_compile_definitions(anvil_exthost_tests PRIVATE ANVIL_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/exthost/data"
  ANVIL_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/core/data"
  ANVIL_VSCODE_DIR="${CMAKE_SOURCE_DIR}/.deps/vscode")
gtest_discover_tests(anvil_exthost_tests)

add_executable(anvil_workbench_tests
  workbench/closed_editors_test.cpp
  workbench/completions_test.cpp
  workbench/definitions_test.cpp
  workbench/hovers_test.cpp
  workbench/document_symbols_test.cpp
  workbench/editor_layout_arrangement_test.cpp
  workbench/editor_layout_model_test.cpp
  workbench/editor_layout_navigation_test.cpp
  workbench/editor_layout_pinned_test.cpp
  workbench/editor_layout_preview_test.cpp
  workbench/editor_layout_test.cpp
  workbench/navigation_history_test.cpp
  workbench/menu_model_test.cpp
  workbench/provider_registry_test.cpp
  workbench/state_store_test.cpp
)
target_link_libraries(anvil_workbench_tests
  PRIVATE anvil::workbench GTest::gtest_main anvil_compile_options)
target_compile_definitions(anvil_workbench_tests PRIVATE
  ANVIL_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/core/data")
gtest_discover_tests(anvil_workbench_tests)

find_package(nlohmann_json REQUIRED)
find_program(ANVIL_NODE node)
add_executable(anvil_exthost_integration_tests
  exthost/activation_integration_test.cpp
  exthost/cancellation_integration_test.cpp
  exthost/definition_integration_test.cpp
  exthost/diagnostics_integration_test.cpp
  exthost/completions_integration_test.cpp
  exthost/hovers_integration_test.cpp
  exthost/document_symbols_integration_test.cpp
  exthost/documents_integration_test.cpp
  exthost/extension_host_test.cpp
  exthost/file_event_integration_test.cpp
  exthost/file_system_integration_test.cpp
  exthost/file_system_providers_integration_test.cpp
  exthost/host_process_test.cpp
  exthost/language_features_integration_test.cpp
  exthost/launch_integration_test.cpp
  exthost/logging_integration_test.cpp
  exthost/workspace_integration_test.cpp
)
target_link_libraries(anvil_exthost_integration_tests
  PRIVATE anvil::exthost nlohmann_json::nlohmann_json GTest::gtest_main anvil_compile_options)
target_compile_definitions(anvil_exthost_integration_tests PRIVATE
  ANVIL_NODE_EXECUTABLE="${ANVIL_NODE}"
  ANVIL_VSCODE_DIR="${CMAKE_SOURCE_DIR}/.deps/vscode"
  ANVIL_FIXTURE_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/hello-extension"
  ANVIL_LANGUAGE_FEATURES_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/language-features-extension"
  ANVIL_DEFINITION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/definition-extension"
  ANVIL_SYMBOLS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/symbols-extension"
  ANVIL_COMPLETIONS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/completions-extension"
  ANVIL_HOVERS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/hovers-extension"
  ANVIL_CANCELLATION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/cancellation-extension"
  ANVIL_DIAGNOSTICS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/diagnostics-extension"
  ANVIL_DOCUMENTS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/documents-extension"
  ANVIL_FILESYSTEM_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/filesystem-extension"
  ANVIL_LOGGING_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/logging-extension"
  ANVIL_FAILING_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/failing-extension"
  ANVIL_WORKSPACE_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/workspace-extension"
  ANVIL_WATCHER_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/watcher-extension"
  ANVIL_ACTIVATION_FS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-fs-extension"
  ANVIL_ACTIVATION_STARTUP_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-startup-extension"
  ANVIL_ACTIVATION_CONTAINS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-contains-extension"
  ANVIL_ACTIVATION_GLOB_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-glob-extension"
  ANVIL_ACTIVATION_LANGUAGE_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-language-extension"
  ANVIL_ACTIVATION_LANGUAGE_CONTRIBUTION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-language-contribution-extension"
  ANVIL_MEMFS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/memfs-extension")
gtest_discover_tests(anvil_exthost_integration_tests)

if(TARGET anvil_ui)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(anvil_ui_tests
    ui/about_test.cpp
    ui/codicons_test.cpp
    ui/command_registry_test.cpp
    ui/default_keybindings_test.cpp
    ui/editor_area_test.cpp
    ui/chunked_line_test.cpp
    ui/editor_view_test.cpp
    ui/explorer_view_test.cpp
    ui/extension_host_bridge_test.cpp
    ui/find_bar_test.cpp
    ui/key_translation_test.cpp
    ui/keybinding_service_test.cpp
    ui/keybindings_reference_test.cpp
    ui/keybindings_store_test.cpp
    ui/main_window_test.cpp
    ui/panel_test.cpp
    ui/problems_view_test.cpp
    ui/quick_open_test.cpp
    ui/quick_pick_test.cpp
    ui/resources_test.cpp
    ui/settings_store_test.cpp
    ui/scroll_bar_test.cpp
    ui/sidebar_test.cpp
    ui/splitter_test.cpp
    ui/seti_icons_test.cpp
    ui/status_bar_test.cpp
    ui/symbol_icons_test.cpp
    ui/completion_icons_test.cpp
  ui/hover_content_test.cpp
  ui/word_completion_provider_test.cpp
    ui/snippet_variables_test.cpp
    ui/tab_strip_test.cpp
    ui/theme_store_test.cpp
    ui/watermark_test.cpp
    ui/title_bar_test.cpp
    ui/window_frame_test.cpp
    ui/window_state_keeper_test.cpp
    ui/view_container_registry_test.cpp
    ui/workbench_colors_test.cpp
    ui/workbench_test.cpp
    ui/zoom_parts_test.cpp
    ui/zoom_sources_test.cpp
    ui/zoom_test.cpp
    ui/ui_test_main.cpp
  )
  target_link_libraries(anvil_ui_tests
    PRIVATE anvil::ui anvil::platform Qt6::Test nlohmann_json::nlohmann_json GTest::gtest anvil_compile_options)
  target_compile_definitions(anvil_ui_tests PRIVATE
    ANVIL_CORE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/core/data"
    ANVIL_CMAKELISTS="${CMAKE_SOURCE_DIR}/CMakeLists.txt"
    ANVIL_UI_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src/ui"
    ANVIL_NODE_EXECUTABLE="${ANVIL_NODE}"
    ANVIL_VSCODE_DIR="${CMAKE_SOURCE_DIR}/.deps/vscode"
    ANVIL_DOCUMENTS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/documents-extension"
    ANVIL_CONTRIBUTIONS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/contributions-extension"
    ANVIL_CONFIGURATION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/configuration-extension"
    ANVIL_DIAGNOSTICS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/diagnostics-extension"
    ANVIL_DEFINITION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/definition-extension"
    ANVIL_SYMBOLS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/symbols-extension"
    ANVIL_COMPLETIONS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/completions-extension"
    ANVIL_HOVERS_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/hovers-extension"
    ANVIL_THEMES_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/themes-extension"
    ANVIL_LANGUAGES_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/languages-extension"
    ANVIL_WORKSPACE_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/workspace-extension"
    ANVIL_ACTIVATION_GLOB_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-glob-extension"
    ANVIL_ACTIVATION_LANGUAGE_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-language-extension"
    ANVIL_ACTIVATION_LANGUAGE_CONTRIBUTION_EXTENSION="${CMAKE_SOURCE_DIR}/tools/exthost-probe/fixtures/activation-language-contribution-extension")
  gtest_discover_tests(anvil_ui_tests)
endif()

find_program(ANVIL_JQ jq)
if(UNIX AND ANVIL_JQ)
  add_test(NAME IssueLinksScript COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/issue_links_test.sh)
endif()
