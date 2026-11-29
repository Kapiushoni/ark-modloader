// The in-game UI lives in a mod (mods/arkml_ui, service "arkml.ui"). The loader only forwards the
// UI entries of ArkModAPI (and drops a mod's UI registrations when it unloads); every call is a
// no-op while no UI mod is loaded.
#pragma once
#include "arkmod.h"

namespace ui {

void AddDraw(ArkDrawFn fn, void* user, const void* owner);
void AddTouch(ArkTouchFn fn, void* user, const void* owner);
void AddToggle(const char* label, int* value, const void* owner);
void RemoveOwner(const void* owner);

int NewWindow(const char* title, const void* owner);
int AddLabel(int window, const char* text);
int AddButton(int window, const char* text, ArkUiFn fn, void* user);
int AddCheck(int window, const char* label, int* value, ArkUiChangedFn fn, void* user);
int AddNumber(int window, const char* label, float* value, float min, float max, float step,
              ArkUiChangedFn fn, void* user);
void SetText(int id, const char* text);
void ShowWindow(int window, int mode);
bool WindowVisible(int window);

void DrawRect(float x, float y, float w, float h, float r, float g, float b, float a);
void DrawText(const char* ascii, float x, float y, float scale, float r, float g, float b);

}  // namespace ui
