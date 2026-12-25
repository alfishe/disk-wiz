# Warnings.cmake — a strict, shared warning set applied via the wtng_warnings interface target.
add_library(wtng_warnings INTERFACE)

if(MSVC)
  # Sources are UTF-8; without this MSVC reads literals in the system code page.
  add_compile_options(/utf-8)
  target_compile_options(wtng_warnings INTERFACE /W4 /permissive- /EHsc)
  target_compile_definitions(wtng_warnings INTERFACE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(wtng_warnings INTERFACE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wnon-virtual-dtor)
endif()

# CI promotes warnings to errors; local builds stay lenient. So does a build of the public tree (no tests): it is
# built by compilers that the development never saw, and a new warning of one of them must not stop a release.
if(DEFINED ENV{CI} AND WTNG_BUILD_TESTS)
  if(MSVC)
    target_compile_options(wtng_warnings INTERFACE /WX)
  else()
    target_compile_options(wtng_warnings INTERFACE -Werror)
  endif()
endif()
