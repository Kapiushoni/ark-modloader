// Engine console variables (IConsoleManager) for native mods: find one by name, read it as a
// number, set it from text. Game thread. The setters are found through the vtables of the
// variable classes libUE4 exports (int, float, string, bool / bit references).
#pragma once
#include <string>

struct ArkModAPI;

namespace cvar {

bool Init(const ArkModAPI* api);  // false if the console manager symbols are missing

struct Var;
Var* Find(const char* name);      // nullptr if the game has no such variable (cached)
float Get(Var* v);
void Set(Var* v, const std::string& value);  // with "set by console" priority, like typing it

std::string Num(float v);         // 3 -> "3", 0.5 -> "0.5"

}  // namespace cvar
