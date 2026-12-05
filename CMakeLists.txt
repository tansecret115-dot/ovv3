cmake_minimum_required(VERSION 3.16)
project(ovv3 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra)
endif()

add_executable(ovv3 src/ovv3.c src/engine.c)
add_executable(tved src/tved.c)

if(UNIX)
  target_link_libraries(ovv3 m)
  target_link_libraries(tved m)
endif()

install(TARGETS ovv3 RUNTIME DESTINATION bin)

enable_testing()
add_test(NAME version COMMAND ovv3 version)
add_test(NAME tved_version COMMAND tved version)
