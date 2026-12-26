cmake_minimum_required(VERSION 3.10)
project(waste CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_executable(wst
  src/value.cpp src/lexer.cpp src/parser.cpp src/resolve.cpp src/transaction.cpp src/interpreter.cpp
  src/builtins.cpp src/terminal.cpp src/system.cpp src/gui.cpp
  src/codec.cpp src/format.cpp src/main.cpp)
target_include_directories(wst PRIVATE src)
find_package(Threads REQUIRED)            # v0.0.4: tasks (coroutines) use threads
target_link_libraries(wst PRIVATE Threads::Threads)
if(MSVC)
  target_link_options(wst PRIVATE /STACK:16777216)
elseif(WIN32)
  target_link_options(wst PRIVATE -Wl,--stack,16777216)
endif()
