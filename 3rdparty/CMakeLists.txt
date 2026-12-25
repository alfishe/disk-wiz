# 3rdparty/CMakeLists.txt — vendored libraries, built from the unmodified sources next to this
# file. Nothing is downloaded. Versions and how to update them: README.md.
find_package(Threads REQUIRED)

# ---- libuv: the event loop of uSockets on Windows, where it has none of its own ----------
if(WIN32)
  file(GLOB uv_sources CONFIGURE_DEPENDS
       ${CMAKE_CURRENT_SOURCE_DIR}/libuv/src/*.c ${CMAKE_CURRENT_SOURCE_DIR}/libuv/src/win/*.c)
  add_library(wtng_uv STATIC ${uv_sources})
  target_include_directories(wtng_uv SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libuv/include)
  target_include_directories(wtng_uv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/libuv/src)
  target_compile_definitions(wtng_uv PRIVATE
    WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 _CRT_DECLARE_NONSTDC_NAMES=0
    _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE)
  target_link_libraries(wtng_uv PUBLIC
    psapi user32 advapi32 iphlpapi userenv ws2_32 dbghelp ole32 shell32)
endif()

# ---- uWebSockets on uSockets: HTTP and WebSocket, no TLS and no compression ---------------
# The server listens on the loopback address only, so neither OpenSSL nor zlib is needed.
file(GLOB usockets_sources CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/uWebSockets/uSockets/src/*.c
     ${CMAKE_CURRENT_SOURCE_DIR}/uWebSockets/uSockets/src/eventing/*.c)
add_library(wtng_uwebsockets STATIC ${usockets_sources})
target_include_directories(wtng_uwebsockets SYSTEM PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/uWebSockets/src
  ${CMAKE_CURRENT_SOURCE_DIR}/uWebSockets/uSockets/src)
target_compile_definitions(wtng_uwebsockets PUBLIC LIBUS_NO_SSL UWS_NO_ZLIB)
target_link_libraries(wtng_uwebsockets PUBLIC Threads::Threads)
if(WIN32)
  target_compile_definitions(wtng_uwebsockets PUBLIC LIBUS_USE_LIBUV WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(wtng_uwebsockets PUBLIC wtng_uv)
endif()

# ---- nlohmann/json: header only ---------------------------------------------------------
add_library(wtng_json INTERFACE)
target_include_directories(wtng_json SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/nlohmann-json/include)

# Their warnings are not ours to fix.
foreach(lib wtng_uv wtng_uwebsockets)
  if(TARGET ${lib})
    target_compile_options(${lib} PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/W0,-w>)
    set_target_properties(${lib} PROPERTIES C_STANDARD 11 FOLDER 3rdparty)
  endif()
endforeach()
