find_package(nlohmann_json REQUIRED)

add_library(anvil_exthost STATIC
  activation_service.cpp
  commands_service.cpp
  configuration_service.cpp
  contributions.cpp
  diagnostics_service.cpp
  documents_service.cpp
  extension_completion_provider.cpp
  extension_definition_provider.cpp
  extension_document_symbol_provider.cpp
  extension_host.cpp
  extension_hover_provider.cpp
  file_event_service.cpp
  file_system_providers.cpp
  file_system_service.cpp
  frame.cpp
  host_process.cpp
  init_data.cpp
  language_features_service.cpp
  logging_service.cpp
  request_router.cpp
  rpc_message.cpp
  session.cpp
  session_logs.cpp
  vscode_types.cpp
  workspace_file_edit.cpp
  workspace_service.cpp
)
add_library(anvil::exthost ALIAS anvil_exthost)

target_include_directories(anvil_exthost PUBLIC include)
target_link_libraries(anvil_exthost
  PUBLIC anvil::core anvil::platform anvil::search nlohmann_json::nlohmann_json
  PRIVATE anvil_compile_options
)
