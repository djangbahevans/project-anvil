add_library(anvil_ui STATIC
  about.cpp
  activity_bar.cpp
  codicon_table.hpp
  codicons.cpp
  symbol_icons.cpp
  completion_icons.cpp
  hover_content.cpp
  hover_controller.cpp
  hover_widget.cpp
  suggest_controller.cpp
  snippet_variables.cpp
  word_completion_provider.cpp
  suggest_widget.cpp
  command_registry.cpp
  default_keybindings.cpp
  editor_area.cpp
  chunked_line.cpp
  line_layout.cpp
  editor_view.cpp
  explorer_model.cpp
  explorer_view.cpp
  extension_host_bridge.cpp
  find_bar.cpp
  highlighting.cpp
  key_translation.cpp
  keybinding_service.cpp
  keybindings_reference.cpp
  keybindings_store.cpp
  menu_style.cpp
  include/anvil/ui/about.hpp
  include/anvil/ui/activity_bar.hpp
  include/anvil/ui/codicons.hpp
  include/anvil/ui/completion_icons.hpp
  include/anvil/ui/suggest_controller.hpp
  include/anvil/ui/hover_content.hpp
  include/anvil/ui/hover_controller.hpp
  include/anvil/ui/word_completion_provider.hpp
  include/anvil/ui/hover_widget.hpp
  include/anvil/ui/suggest_widget.hpp
  include/anvil/ui/command_registry.hpp
  include/anvil/ui/default_keybindings.hpp
  include/anvil/ui/editor_area.hpp
  include/anvil/ui/chunked_line.hpp
  include/anvil/ui/line_layout.hpp
  include/anvil/ui/editor_view.hpp
  include/anvil/ui/explorer_model.hpp
  include/anvil/ui/explorer_view.hpp
  include/anvil/ui/find_bar.hpp
  include/anvil/ui/highlighting.hpp
  include/anvil/ui/key_translation.hpp
  include/anvil/ui/keybinding_service.hpp
  include/anvil/ui/keybindings_reference.hpp
  include/anvil/ui/keybindings_store.hpp
  include/anvil/ui/main_window.hpp
  include/anvil/ui/menu_style.hpp
  include/anvil/ui/painted_accessibility.hpp
  include/anvil/ui/panel.hpp
  include/anvil/ui/problems_view.hpp
  include/anvil/ui/quick_open.hpp
  include/anvil/ui/quick_pick.hpp
  include/anvil/ui/resources.hpp
  include/anvil/ui/scroll_animator.hpp
  include/anvil/ui/scroll_bar.hpp
  include/anvil/ui/seti_icons.hpp
  include/anvil/ui/settings_store.hpp
  include/anvil/ui/sidebar.hpp
  include/anvil/ui/splitter.hpp
  include/anvil/ui/status_bar.hpp
  include/anvil/ui/tab_strip.hpp
  include/anvil/ui/theme_store.hpp
  include/anvil/ui/title_bar.hpp
  include/anvil/ui/view_container_registry.hpp
  include/anvil/ui/view_container_stack.hpp
  include/anvil/ui/watched_file.hpp
  include/anvil/ui/watermark.hpp
  include/anvil/ui/open_files_watcher.hpp
  include/anvil/ui/window_frame.hpp
  include/anvil/ui/window_state_keeper.hpp
  include/anvil/ui/workbench.hpp
  include/anvil/ui/workbench_colors.hpp
  include/anvil/ui/zoom.hpp
  main_window.cpp
  painted_accessibility.cpp
  panel.cpp
  problems_view.cpp
  quick_open.cpp
  quick_pick.cpp
  resources.cpp
  scroll_animator.cpp
  scroll_bar.cpp
  seti_icon_table.hpp
  seti_icons.cpp
  settings_store.cpp
  sidebar.cpp
  splitter.cpp
  status_bar.cpp
  tab_strip.cpp
  theme_store.cpp
  title_bar.cpp
  view_container_registry.cpp
  view_container_stack.cpp
  watched_file.cpp
  watermark.cpp
  open_files_watcher.cpp
  window_frame.cpp
  window_state_keeper.cpp
  workbench.cpp
  workbench_colors.cpp
  wheel_input.cpp
  zoom.cpp
)
add_library(anvil::ui ALIAS anvil_ui)

set_target_properties(anvil_ui PROPERTIES AUTOMOC ON)
qt_add_resources(anvil_ui anvil_codicons
  PREFIX /anvil/codicons
  BASE ${CMAKE_SOURCE_DIR}/resources/codicons
  FILES ${CMAKE_SOURCE_DIR}/resources/codicons/codicon.ttf)
qt_add_resources(anvil_ui anvil_seti
  PREFIX /anvil/seti
  BASE ${CMAKE_SOURCE_DIR}/resources/seti
  FILES ${CMAKE_SOURCE_DIR}/resources/seti/seti.woff)
target_include_directories(anvil_ui PUBLIC include)
target_compile_definitions(anvil_ui PRIVATE ANVIL_VERSION="${PROJECT_VERSION}")
target_link_libraries(anvil_ui
  PUBLIC Qt6::Widgets anvil::core anvil::exthost anvil::search anvil::workbench
  PRIVATE anvil::platform anvil_compile_options
)
target_compile_definitions(anvil_ui PRIVATE ANVIL_THEMES_SOURCE_DIR="${CMAKE_SOURCE_DIR}/resources/themes")
