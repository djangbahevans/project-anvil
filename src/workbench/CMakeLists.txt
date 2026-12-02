find_package(nlohmann_json REQUIRED)

add_library(anvil_workbench STATIC
  closed_editors.cpp
  completions.cpp
  definitions.cpp
  hovers.cpp
  document_symbols.cpp
  include/anvil/workbench/completions.hpp
  include/anvil/workbench/definitions.hpp
  include/anvil/workbench/hovers.hpp
  include/anvil/workbench/document_symbols.hpp
  include/anvil/workbench/provider_search.hpp
  include/anvil/workbench/closed_editors.hpp
  editor_layout.cpp
  include/anvil/workbench/editor_layout.hpp
  include/anvil/workbench/menu_model.hpp
  include/anvil/workbench/menu_table.hpp
  include/anvil/workbench/navigation_history.hpp
  include/anvil/workbench/provider_registry.hpp
  menu_model.cpp
  navigation_history.cpp
  include/anvil/workbench/state_store.hpp
  state_store.cpp
)
add_library(anvil::workbench ALIAS anvil_workbench)

target_include_directories(anvil_workbench PUBLIC include)
target_link_libraries(anvil_workbench
  PUBLIC anvil::core anvil::exthost nlohmann_json::nlohmann_json
  PRIVATE anvil::platform anvil_compile_options
)
