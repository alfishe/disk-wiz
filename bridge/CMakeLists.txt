# bridge/CMakeLists.txt — wtng-mcp-bridge: MCP over stdio, forwarded to `wtng-cli serve`.
# It must stay light: no engine, no uWebSockets.
add_library(wtng_bridge STATIC src/bridge.cpp src/http_client.cpp src/launcher.cpp)
target_include_directories(wtng_bridge PUBLIC src)
target_link_libraries(wtng_bridge PUBLIC wtng_instance PRIVATE wtng_json wtng_warnings)
if(WIN32)
  target_link_libraries(wtng_bridge PUBLIC ws2_32)
endif()
find_package(Threads REQUIRED)
target_link_libraries(wtng_bridge PUBLIC Threads::Threads)

add_executable(wtng_mcp_bridge src/main.cpp)
set_target_properties(wtng_mcp_bridge PROPERTIES OUTPUT_NAME wtng-mcp-bridge)
target_link_libraries(wtng_mcp_bridge PRIVATE wtng_bridge wtng_warnings)

if(WTNG_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(WTNG_BUILD_FUZZ)
  add_subdirectory(fuzz)
endif()
