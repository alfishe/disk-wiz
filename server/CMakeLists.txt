# server/CMakeLists.txt — the agent server behind `wtng-cli serve` (doc/18-agent-server.md).
# How a server is found. A library of its own, as the bridge needs it but not the engine.
add_library(wtng_instance STATIC src/instance.cpp)
target_include_directories(wtng_instance PUBLIC src ${CMAKE_SOURCE_DIR}/core/include)   # state_dir.hpp, header only
target_link_libraries(wtng_instance PRIVATE wtng_json wtng_shared_io wtng_warnings)

add_library(wtng_server STATIC
  src/registry.cpp
  src/mcp.cpp
  src/service.cpp
  src/origin.cpp
  src/volumes.cpp
  src/http_server.cpp
  src/serve.cpp
)
target_include_directories(wtng_server PUBLIC src)
target_link_libraries(wtng_server PUBLIC wtng_core wtng_json wtng_instance PRIVATE wtng_uwebsockets wtng_warnings)
target_include_directories(wtng_server PRIVATE ${CMAKE_SOURCE_DIR}/core/src)   # platform/win/directory.hpp
if(APPLE)
  target_link_libraries(wtng_server PRIVATE "-framework CoreFoundation")
endif()
target_compile_definitions(wtng_server PRIVATE WTNG_VERSION="${PROJECT_VERSION}")

if(WTNG_BUILD_TESTS)
  add_subdirectory(tests)
endif()
if(WTNG_BUILD_FUZZ)
  add_subdirectory(fuzz)
endif()
