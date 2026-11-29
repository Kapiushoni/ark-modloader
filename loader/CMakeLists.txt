cmake_minimum_required(VERSION 3.18)
project(arkmodloader C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(arkmodloader SHARED
    src/main.cpp src/json.cpp src/manifest.cpp src/pak.cpp src/elfsym.cpp src/sdk.cpp src/events.cpp src/i18n.cpp src/hook.cpp src/engine.cpp src/dispatch.cpp src/mods.cpp src/log.cpp src/ui_forward.cpp src/lua_runtime.cpp
    src/script/host.cpp src/script/ue.cpp src/script/api.cpp)

# Lua 5.4.7 (vendored, MIT): built as C into the loader.
file(GLOB LUA_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/lua/*.c)
add_library(lua_static STATIC ${LUA_SOURCES})
target_compile_options(lua_static PRIVATE -O2 -fvisibility=hidden -fPIC -w)
target_compile_definitions(lua_static PRIVATE LUA_USE_LINUX)
target_include_directories(arkmodloader PRIVATE lua)
target_link_libraries(arkmodloader PRIVATE lua_static)
# AngelScript 2.39.0 (vendored, zlib license; one documented change, see angelscript/VERSION.txt).
file(GLOB AS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/angelscript/source/*.cpp)
add_library(angelscript_static STATIC ${AS_SOURCES} angelscript/source/as_callfunc_arm64_gcc.S
    angelscript/add_on/scriptstdstring/scriptstdstring.cpp angelscript/add_on/scriptstdstring/scriptstdstring_utils.cpp
    angelscript/add_on/scriptarray/scriptarray.cpp angelscript/add_on/scriptdictionary/scriptdictionary.cpp
    angelscript/add_on/scriptmath/scriptmath.cpp angelscript/add_on/scriptbuilder/scriptbuilder.cpp)
target_include_directories(angelscript_static PUBLIC angelscript/include angelscript/add_on)
target_compile_options(angelscript_static PRIVATE -O2 -fvisibility=hidden -fPIC -fno-strict-aliasing -w)
target_link_libraries(arkmodloader PRIVATE angelscript_static)
target_include_directories(arkmodloader PRIVATE include src)
target_compile_options(arkmodloader PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(arkmodloader PRIVATE log dl)
target_link_options(arkmodloader PRIVATE -static-libstdc++ -Wl,--gc-sections -s)

# Example mods
foreach(mod hello_menu cheat_menu perf)
    add_library(${mod} SHARED ../mods/${mod}/${mod}.cpp)
    target_include_directories(${mod} PRIVATE include)
    target_compile_options(${mod} PRIVATE -fvisibility=hidden -O2 -Wall)
    target_link_options(${mod} PRIVATE -static-libstdc++ -s)
    set_target_properties(${mod} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)
endforeach()

# The in-game UI as a mod (mods/arkml_ui, id "arkml.ui"): built from its own sources plus the
# loader's engine helpers, talking to the loader only through ArkModAPI and the "loader" service.
add_library(arkml_ui SHARED ../mods/arkml_ui/src/main.cpp ../mods/arkml_ui/src/ui.cpp ../mods/arkml_ui/src/umg.cpp
    ../mods/arkml_ui/src/shim.cpp ../mods/arkml_ui/src/script_ui.cpp src/engine.cpp src/elfsym.cpp src/i18n.cpp)
target_include_directories(arkml_ui PRIVATE ../mods/arkml_ui/src include src angelscript/include)
target_compile_options(arkml_ui PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(arkml_ui PRIVATE log dl)
target_link_options(arkml_ui PRIVATE -static-libstdc++ -Wl,--gc-sections -s)
set_target_properties(arkml_ui PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# Zygisk module of the Magisk package (phone): injects libarkmodloader.so into the game process.
add_library(arkml_zygisk SHARED ../magisk/zygisk/module.cpp)
target_compile_options(arkml_zygisk PRIVATE -fvisibility=hidden -fno-exceptions -fno-rtti -fno-threadsafe-statics -O2 -Wall)
target_link_libraries(arkml_zygisk PRIVATE log)
target_link_options(arkml_zygisk PRIVATE -static-libstdc++ -Wl,--gc-sections -s)
set_target_properties(arkml_zygisk PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/zygisk)
