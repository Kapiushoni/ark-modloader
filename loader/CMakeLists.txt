cmake_minimum_required(VERSION 3.18)
project(arkmodloader C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# -DARKML_STRIP=OFF keeps the symbols (same code and addresses), to read crash backtraces.
option(ARKML_STRIP "Strip the built libraries" ON)
if(ARKML_STRIP)
    set(ARKML_STRIP_FLAG -s)
endif()

add_library(arkmodloader SHARED
    src/main.cpp src/crash.cpp src/json.cpp src/manifest.cpp src/pak.cpp src/elfsym.cpp src/sdk.cpp src/events.cpp src/hook.cpp src/engine.cpp src/dispatch.cpp src/mods.cpp src/log.cpp src/ui_forward.cpp
    src/script/host.cpp src/script/ue.cpp src/script/api.cpp src/script/native_hook.cpp)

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
target_link_options(arkmodloader PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})

# Example mods
foreach(mod hello_menu cheat_menu perf)
    add_library(${mod} SHARED ../mods/${mod}/${mod}.cpp)
    target_include_directories(${mod} PRIVATE include)
    target_compile_options(${mod} PRIVATE -fvisibility=hidden -O2 -Wall)
    target_link_options(${mod} PRIVATE -static-libstdc++ ${ARKML_STRIP_FLAG})
    set_target_properties(${mod} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)
endforeach()

# The in-game UI as a mod (mods/arkml_ui, id "arkml.ui"): built from its own sources plus the
# loader's engine helpers, talking to the loader only through ArkModAPI and the "loader" service.
add_library(arkml_ui SHARED ../mods/arkml_ui/src/main.cpp ../mods/arkml_ui/src/ui.cpp ../mods/shared/umg.cpp
    ../mods/shared/shim.cpp ../mods/arkml_ui/src/script_ui.cpp ../mods/shared/texture.cpp ../mods/shared/i18n.cpp src/engine.cpp src/elfsym.cpp)
target_include_directories(arkml_ui PRIVATE ../mods/arkml_ui/src ../mods/shared include src angelscript/include)
target_compile_options(arkml_ui PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(arkml_ui PRIVATE log dl)
target_link_options(arkml_ui PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(arkml_ui PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# The MODS screen (mods/arkml_modmenu, id "arkml.modmenu"), built on arkml.ui's service.
add_library(arkml_modmenu SHARED ../mods/arkml_modmenu/src/main.cpp ../mods/arkml_modmenu/src/menu.cpp
    ../mods/shared/umg.cpp ../mods/shared/texture.cpp ../mods/shared/shim.cpp ../mods/shared/i18n.cpp
    src/engine.cpp src/elfsym.cpp)
target_include_directories(arkml_modmenu PRIVATE ../mods/arkml_modmenu/src ../mods/shared include src)
target_compile_options(arkml_modmenu PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(arkml_modmenu PRIVATE log dl)
target_link_options(arkml_modmenu PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(arkml_modmenu PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# Languages and translations (mods/arkml_i18n, id "arkml.i18n"): the "arkml.i18n" service.
add_library(arkml_i18n SHARED ../mods/arkml_i18n/src/main.cpp ../mods/arkml_i18n/src/locres.cpp
    ../mods/shared/shim.cpp src/engine.cpp src/elfsym.cpp)
target_include_directories(arkml_i18n PRIVATE ../mods/arkml_i18n/src ../mods/shared include src)
target_compile_options(arkml_i18n PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(arkml_i18n PRIVATE log dl)
target_link_options(arkml_i18n PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(arkml_i18n PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# Developer Tools (mods/devtools): object browser / inspector, console, log, stats; uses arkml.ui 1.2.
add_library(devtools SHARED ../mods/devtools/src/main.cpp ../mods/devtools/src/reflect.cpp
    ../mods/shared/shim.cpp src/engine.cpp src/elfsym.cpp)
target_include_directories(devtools PRIVATE ../mods/devtools/src ../mods/shared include src)
target_compile_options(devtools PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(devtools PRIVATE log dl)
target_link_options(devtools PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(devtools PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# Graphics (mods/graphics): engine console variables with presets; uses arkml.ui 1.2.
add_library(graphics SHARED ../mods/graphics/src/main.cpp ../mods/shared/cvar.cpp)
target_include_directories(graphics PRIVATE ../mods/graphics/src ../mods/shared include)
target_compile_options(graphics PRIVATE -fvisibility=hidden -O2 -Wall)
target_link_libraries(graphics PRIVATE log dl)
target_link_options(graphics PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(graphics PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/mods)

# Zygisk module of the Magisk package (phone): injects libarkmodloader.so into the game process.
add_library(arkml_zygisk SHARED ../magisk/zygisk/module.cpp)
target_compile_options(arkml_zygisk PRIVATE -fvisibility=hidden -fno-exceptions -fno-rtti -fno-threadsafe-statics -O2 -Wall)
target_link_libraries(arkml_zygisk PRIVATE log)
target_link_options(arkml_zygisk PRIVATE -static-libstdc++ -Wl,--gc-sections ${ARKML_STRIP_FLAG})
set_target_properties(arkml_zygisk PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/zygisk)
