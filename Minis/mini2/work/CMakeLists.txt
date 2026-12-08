# Mini 2: pgasnet core library, tests and (later) transports, benchmarks and apps.
#
#   include/   public headers (shmem.h, pgasnet/pgx.h, pgasnet/loopback.h)
#   src/       library sources (core, loopback fabric; transports are added here)
#   tests/     one executable, all tests, run with ctest
cmake_minimum_required(VERSION 3.20)
project(pgasnet LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Course rule: clang or gcc, not Apple's Xcode clang.
if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
  message(FATAL_ERROR "Apple clang is not allowed. Configure with "
                      "-DCMAKE_CXX_COMPILER=$(brew --prefix llvm)/bin/clang++")
endif()

option(PGASNET_TRACE "Record per-operation stage timestamps (see pgx_trace_dump)" OFF)
option(PGASNET_WERROR "Treat warnings as errors" ON)
option(PGASNET_BUILD_TESTS "Build the test executable" ON)
option(PGASNET_WITH_GRPC "Build the optional gRPC transport (src/transport_grpc*.cpp)" OFF)
# Debug aid, do not benchmark with these on: address (ASan+UBSan) or thread (TSan).
set(PGASNET_SANITIZE "" CACHE STRING "Sanitizer: address, thread, or empty")
set_property(CACHE PGASNET_SANITIZE PROPERTY STRINGS "" address thread)

set(PGASNET_FLAGS -Wall -Wextra -Wpedantic)
if(PGASNET_WERROR)
  list(APPEND PGASNET_FLAGS -Werror)
endif()
# The heap is raw memory read and written through many integer types, so type-based alias analysis
# must not assume otherwise.
list(APPEND PGASNET_FLAGS -fno-strict-aliasing)
if(PGASNET_SANITIZE STREQUAL "address")
  list(APPEND PGASNET_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer -g)
  set(PGASNET_LINK_FLAGS -fsanitize=address,undefined)
elseif(PGASNET_SANITIZE STREQUAL "thread")
  list(APPEND PGASNET_FLAGS -fsanitize=thread -fno-omit-frame-pointer -g)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(APPEND PGASNET_FLAGS -Wno-tsan)  # GCC warns that it does not model atomic_thread_fence (src/seqlock.cpp)
  endif()
  set(PGASNET_LINK_FLAGS -fsanitize=thread)
elseif(NOT PGASNET_SANITIZE STREQUAL "")
  message(FATAL_ERROR "PGASNET_SANITIZE must be address, thread, or empty")
endif()

find_package(Threads REQUIRED)

# Compile the sources once, then package them as the .a and the .so deliverables.
file(GLOB_RECURSE PGASNET_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
if(NOT PGASNET_WITH_GRPC)
  list(FILTER PGASNET_SOURCES EXCLUDE REGEX "/transport_grpc[^/]*\\.cpp$")
endif()
# The single-PE stand-in for ConfigFromEnv/MakeTransport is used only until a real transport exists.
set(PGASNET_HAS_TRANSPORT FALSE)
foreach(f IN LISTS PGASNET_SOURCES)
  if(f MATCHES "/transport_[^/]*\\.cpp$")
    set(PGASNET_HAS_TRANSPORT TRUE)
  endif()
endforeach()
if(NOT PGASNET_HAS_TRANSPORT)
  list(APPEND PGASNET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/stub/init_stub.cpp)
endif()
add_library(pgasnet_obj OBJECT ${PGASNET_SOURCES})
target_include_directories(pgasnet_obj PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
                                       PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(pgasnet_obj PRIVATE ${PGASNET_FLAGS})
set_target_properties(pgasnet_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(PGASNET_TRACE)
  target_compile_definitions(pgasnet_obj PRIVATE PGASNET_TRACE)
endif()

add_library(pgasnet STATIC $<TARGET_OBJECTS:pgasnet_obj>)
add_library(pgasnet_shared SHARED $<TARGET_OBJECTS:pgasnet_obj>)
set_target_properties(pgasnet_shared PROPERTIES OUTPUT_NAME pgasnet)
foreach(lib pgasnet pgasnet_shared)
  target_include_directories(${lib} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(${lib} PUBLIC Threads::Threads)
  if(PGASNET_SANITIZE)
    target_link_options(${lib} PUBLIC ${PGASNET_LINK_FLAGS})
  endif()
endforeach()

# Demo apps and benchmarks: every apps/*.cpp and bench/*.cpp becomes an executable of the same name.
option(PGASNET_BUILD_APPS "Build the demo apps in apps/" ON)
option(PGASNET_BUILD_BENCH "Build the benchmarks in bench/" ON)
set(PGASNET_PROGRAM_SOURCES "")
if(PGASNET_BUILD_APPS)
  file(GLOB PGASNET_APP_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/apps/*.cpp)
  list(APPEND PGASNET_PROGRAM_SOURCES ${PGASNET_APP_SOURCES})
endif()
if(PGASNET_BUILD_BENCH)
  file(GLOB PGASNET_BENCH_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.cpp)
  list(APPEND PGASNET_PROGRAM_SOURCES ${PGASNET_BENCH_SOURCES})
endif()
foreach(src IN LISTS PGASNET_PROGRAM_SOURCES)
  get_filename_component(prog ${src} NAME_WE)
  add_executable(${prog} ${src})
  target_link_libraries(${prog} PRIVATE pgasnet)
  target_compile_options(${prog} PRIVATE ${PGASNET_FLAGS})
endforeach()

if(PGASNET_BUILD_TESTS)
  enable_testing()
  file(GLOB PGASNET_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp)
  add_executable(pgasnet_tests ${PGASNET_TEST_SOURCES})
  target_link_libraries(pgasnet_tests PRIVATE pgasnet)
  target_include_directories(pgasnet_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)  # contract tests use internals
  target_compile_options(pgasnet_tests PRIVATE ${PGASNET_FLAGS})
  add_test(NAME core COMMAND pgasnet_tests)
  set_tests_properties(core PROPERTIES TIMEOUT 300)
endif()
if(PGASNET_BUILD_TESTS AND TARGET config_table)
  # Self-checking: exits non-zero on a torn read, a backwards generation or a stale final read.
  foreach(mode cached seqlock rpc)
    add_test(NAME config_table_${mode}
             COMMAND config_table --loopback 4 --mode ${mode} --reads 20000 --updates 100 --update-us 100)
  endforeach()
endif()
if(PGASNET_BUILD_TESTS AND TARGET ratelimit)
  # Self-checking: exactly min(limit, PEs * requests) reservations must be accepted.
  add_test(NAME ratelimit_loopback
           COMMAND ratelimit --loopback 4 --limit 1000 --requests 700)
endif()
