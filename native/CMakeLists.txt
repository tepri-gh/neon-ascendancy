cmake_minimum_required(VERSION 3.25)
project(neon_ascendancy_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(NEON_BUILD_PLUGIN "Build the Windows RED4ext plugin DLL" OFF)
option(NEON_BUILD_TESTS  "Build host native unit tests" ON)

set(NEON_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(NEON_SQLITE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite")

if(NOT EXISTS "${NEON_SQLITE_DIR}/sqlite3.c" OR NOT EXISTS "${NEON_SQLITE_DIR}/sqlite3.h")
  message(FATAL_ERROR "Missing SQLite amalgamation in ${NEON_SQLITE_DIR}. Run tools/fetch-native-deps.sh first.")
endif()

# 1. Embedded SQLite3 amalgamation (R-Tree enabled, thread-safe, strict SQL).
add_library(neon_sqlite STATIC "${NEON_SQLITE_DIR}/sqlite3.c")
target_include_directories(neon_sqlite PUBLIC "${NEON_SQLITE_DIR}")
target_compile_definitions(neon_sqlite PUBLIC
  SQLITE_ENABLE_RTREE=1
  SQLITE_THREADSAFE=1
  SQLITE_DQS=0
  SQLITE_DEFAULT_FOREIGN_KEYS=1
  SQLITE_OMIT_DEPRECATED=1
  SQLITE_ENABLE_FTS5=0
)
if(MSVC)
  target_compile_options(neon_sqlite PRIVATE /W0)
else()
  target_compile_options(neon_sqlite PRIVATE -w)
  find_package(Threads REQUIRED)
  target_link_libraries(neon_sqlite PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()

# 2. Embedded SQL schemas generated from data/schema/*.sql (single source of truth).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(NEON_SCHEMA_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_schemas.hpp")
add_custom_command(
  OUTPUT "${NEON_SCHEMA_HEADER}"
  COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/schema/embed_sql.py"
    "${NEON_REPO_ROOT}/data/schema/world_v1.sql"
    "${NEON_REPO_ROOT}/data/schema/playthrough_v1.sql"
    "${NEON_REPO_ROOT}/data/schema/playthrough_v2.sql"
    "${NEON_SCHEMA_HEADER}"
  DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/schema/embed_sql.py"
    "${NEON_REPO_ROOT}/data/schema/world_v1.sql"
    "${NEON_REPO_ROOT}/data/schema/playthrough_v1.sql"
    "${NEON_REPO_ROOT}/data/schema/playthrough_v2.sql"
  COMMENT "Embedding data/schema/*.sql into embedded_schemas.hpp"
)
add_custom_target(neon_schema_gen DEPENDS "${NEON_SCHEMA_HEADER}")
add_library(neon_schema INTERFACE)
add_dependencies(neon_schema neon_schema_gen)
target_include_directories(neon_schema INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# Strict warning helper for our own code.
function(neon_apply_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endfunction()

# 3. Pure C++20 causal simulation engine & era policy (zero Windows.h, SQLite, or RedLib).
add_library(neon_sim STATIC
  lib/sim/assault.cpp
  lib/sim/assault.hpp
  lib/sim/bounty_plan.cpp
  lib/sim/bounty_plan.hpp
  lib/sim/clock.cpp
  lib/sim/clock.hpp
  lib/sim/comms.cpp
  lib/sim/comms.hpp
  lib/sim/contract_runner.cpp
  lib/sim/contract_runner.hpp
  lib/sim/economy.cpp
  lib/sim/economy.hpp
  lib/sim/era.cpp
  lib/sim/era.hpp
  lib/sim/espionage.cpp
  lib/sim/espionage.hpp
  lib/sim/faction_ai.cpp
  lib/sim/faction_ai.hpp
  lib/sim/garrison.cpp
  lib/sim/garrison.hpp
  lib/sim/hud_notices.cpp
  lib/sim/hud_notices.hpp
  lib/sim/map_overlay.cpp
  lib/sim/map_overlay.hpp
  lib/sim/market.cpp
  lib/sim/market.hpp
  lib/sim/military.cpp
  lib/sim/military.hpp
  lib/sim/modifiers.cpp
  lib/sim/modifiers.hpp
  lib/sim/people.cpp
  lib/sim/people.hpp
  lib/sim/politics.cpp
  lib/sim/politics.hpp
  lib/sim/sim.cpp
  lib/sim/sim.hpp
  lib/sim/special_tech.cpp
  lib/sim/special_tech.hpp
  lib/sim/squad_tactics.cpp
  lib/sim/squad_tactics.hpp
  lib/sim/territory.cpp
  lib/sim/territory.hpp
  lib/sim/transit.cpp
  lib/sim/transit.hpp
  lib/sim/transit_dispatch.cpp
  lib/sim/transit_dispatch.hpp
  lib/sim/world_sim.cpp
  lib/sim/world_sim.hpp
)
target_include_directories(neon_sim PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib/sim")
neon_apply_warnings(neon_sim)

# 4. SQLite store + durable revision-watermark checkpointing.
add_library(neon_store STATIC
  lib/store/store.cpp
  lib/store/store.hpp
  lib/store/world_sim_codec.cpp
  lib/store/world_sim_codec.hpp
)
target_include_directories(neon_store PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib/store")
target_link_libraries(neon_store PUBLIC neon_sim neon_schema neon_sqlite)
neon_apply_warnings(neon_store)

# 5. Host offline unit tests (Linux/native).
if(NEON_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  add_executable(neon_tests tests/test_main.cpp tests/test_economy.cpp tests/test_territory.cpp tests/test_politics.cpp tests/test_military.cpp tests/test_espionage.cpp tests/test_market.cpp tests/test_faction_ai.cpp tests/test_world_sim.cpp tests/test_world_sim_store.cpp tests/test_map_overlay.cpp tests/test_special_tech.cpp tests/test_contract_runner.cpp tests/test_transit_dispatch.cpp tests/test_bounty_plan.cpp tests/test_comms.cpp)
  target_link_libraries(neon_tests PRIVATE neon_store neon_sim)
  neon_apply_warnings(neon_tests)
  add_test(
    NAME neon_core_tests
    COMMAND neon_tests "${NEON_REPO_ROOT}/dist/world.db"
  )
endif()

# 6. Windows RED4ext + RedLib native plugin DLL.
if(NEON_BUILD_PLUGIN)
  set(RED4EXT_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/RED4ext.SDK")
  set(REDLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/RedLib")
  if(NOT EXISTS "${RED4EXT_SDK_DIR}/CMakeLists.txt" OR NOT EXISTS "${REDLIB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Missing RED4ext.SDK or RedLib in native/third_party/. Run tools/fetch-native-deps.sh first.")
  endif()

  set(RED4EXT_HEADER_ONLY OFF CACHE BOOL "" FORCE)
  set(RED4EXT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(RED4EXT_INSTALL OFF CACHE BOOL "" FORCE)

  # Linux filesystems are case-sensitive while RED4ext.SDK includes a few
  # headers with Windows-style mixed casing (e.g. RED4ext/rtti/IType.hpp).
  # Feed clang-cl a build-local VFS overlay instead of modifying vendored code.
  if(CMAKE_HOST_UNIX AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(NEON_VFS_OVERLAY "${CMAKE_CURRENT_BINARY_DIR}/red4ext_vfs.yaml")
    file(WRITE "${NEON_VFS_OVERLAY}"
"version: 0
case-sensitive: false
roots:
  - name: \"${RED4EXT_SDK_DIR}/include/RED4ext/rtti\"
    type: directory
    contents:
      - name: \"ERTTIType.hpp\"
        type: file
        external-contents: \"${RED4EXT_SDK_DIR}/include/RED4ext/RTTI/ERTTIType.hpp\"
      - name: \"IType.hpp\"
        type: file
        external-contents: \"${RED4EXT_SDK_DIR}/include/RED4ext/RTTI/IType.hpp\"
      - name: \"IType-inl.hpp\"
        type: file
        external-contents: \"${RED4EXT_SDK_DIR}/include/RED4ext/RTTI/IType-inl.hpp\"
  - name: \"${RED4EXT_SDK_DIR}/include/RED4ext/Scripting/Natives\"
    type: directory
    contents:
      - name: \"AnimKeyFrames.hpp\"
        type: file
        external-contents: \"${RED4EXT_SDK_DIR}/include/RED4ext/Scripting/Natives/animKeyFrames.hpp\"
")
    set(NEON_VFS_FLAG "-clang:-ivfsoverlay${NEON_VFS_OVERLAY}")
  endif()

  add_subdirectory("${RED4EXT_SDK_DIR}" third_party_red4ext EXCLUDE_FROM_ALL)
  add_subdirectory("${REDLIB_DIR}" third_party_redlib EXCLUDE_FROM_ALL)

  if(DEFINED NEON_VFS_FLAG)
    target_compile_options(RED4ext.SDK PUBLIC "${NEON_VFS_FLAG}")
  endif()

  add_library(NeonAscendancy SHARED plugin/Main.cpp)
  set_target_properties(NeonAscendancy PROPERTIES
    PREFIX ""
    SUFFIX ".dll"
  )
  target_link_libraries(NeonAscendancy PRIVATE
    neon_store
    neon_sim
    RED4ext::SDK
    RedLib
  )
  # Suppress third-party header warnings while keeping strict /W4 /WX on our code.
  target_include_directories(NeonAscendancy SYSTEM PRIVATE
    "${RED4EXT_SDK_DIR}/include"
    "${RED4EXT_SDK_DIR}/vendor/D3D12MemAlloc"
    "${REDLIB_DIR}/include"
    "${REDLIB_DIR}/vendor"
  )
  neon_apply_warnings(NeonAscendancy)
endif()

# Street Racing module, embedded tracks catalog, and unit tests
set(NEON_RACING_TRACKS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_racing_tracks.hpp")
set(NEON_RACING_EMBED_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/generated/embed_racing_tracks.py")
file(GENERATE OUTPUT "${NEON_RACING_EMBED_SCRIPT}" CONTENT     [=[
import json
from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:])
catalog = json.dumps(json.loads(source.read_text(encoding="utf-8")),
                     separators=(",", ":"), ensure_ascii=True).encode("ascii")
rows = [",".join(str(byte) for byte in catalog[i:i + 24])
        for i in range(0, len(catalog), 24)]
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text(
    "#pragma once\n"
    "#include <string_view>\n"
    "namespace neon::sim {\n"
    "inline constexpr char kRacingTracksBytes[] = {\n"
    + ",\n".join(rows)
    + "\n};\n"
    "inline constexpr std::string_view kEmbeddedRacingTracksJson("
    "kRacingTracksBytes, sizeof(kRacingTracksBytes));\n"
    "}\n",
    encoding="ascii",
)
]=])
add_custom_command(
  OUTPUT "${NEON_RACING_TRACKS_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" "${NEON_RACING_EMBED_SCRIPT}"
    "${NEON_REPO_ROOT}/data/racing/tracks.json"
    "${NEON_RACING_TRACKS_HEADER}"
  DEPENDS "${NEON_REPO_ROOT}/data/racing/tracks.json" "${NEON_RACING_EMBED_SCRIPT}"
  COMMENT "Embedding data/racing/tracks.json into embedded_racing_tracks.hpp"
  VERBATIM
)
add_custom_target(neon_racing_tracks_gen DEPENDS "${NEON_RACING_TRACKS_HEADER}")
add_dependencies(neon_sim neon_racing_tracks_gen)
target_include_directories(neon_sim PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_sources(neon_sim PRIVATE
  lib/sim/street_racing.cpp
  lib/sim/street_racing.hpp
)
if(TARGET neon_tests)
  target_sources(neon_tests PRIVATE tests/test_street_racing.cpp)
endif()
