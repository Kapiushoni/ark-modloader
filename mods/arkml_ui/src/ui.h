// In-game UI owned by the loader: the MODS button + panel made of UMG widgets (mods list with ON/OFF
// and each mod's toggles; in the main menu a MODS entry copied from EXIT), plus draw/touch services
// for mods (HUD canvas after AShooterHUD::DrawHUD; touches read at the Slate level).
#pragma once
#include <string>
#include <vector>

#include "arkmod.h"
#include "arkml_services.h"

namespace ui {

bool Init();  // call once the engine is ready

void AddDraw(ArkDrawFn fn, void* user, const void* owner);
void AddTouch(ArkTouchFn fn, void* user, const void* owner);
void AddToggle(const char* label, int* value, const void* owner);
void RemoveOwner(const void* owner);

// Mod windows (any thread; widgets are built on the game thread when first shown).
// Ids are > 0; 0 means failure. A window is listed under its mod in the MODS panel.
int NewWindow(const char* title, const void* owner);
int AddLabel(int window, const char* text);
int AddButton(int window, const char* text, ArkUiFn fn, void* user);
int AddCheck(int window, const char* label, int* value, ArkUiChangedFn fn, void* user);
int AddNumber(int window, const char* label, float* value, float min, float max, float step,
              ArkUiChangedFn fn, void* user);
// v3 (see ArkUiService in arkml_services.h)
int AddHeader(int window, const char* text);
int AddSeparator(int window);
int AddSpacer(int window, float height);
int BeginRow(int window);
int EndRow(int window);
int AddTab(int window, const char* title);
int AddChoice(int window, const char* label, const char* options, int* index, ArkUiChangedFn fn, void* user);
int AddSlider(int window, const char* label, float* value, float min, float max, float step, ArkUiChangedFn fn,
              void* user);
int AddInput(int window, const char* label, char* buf, int size, ArkUiTextFn fn, void* user);
int AddProgress(int window, const char* label, const float* value);
int AddImage(int window, const char* path, float width, float height);
void Remove(int id);
void SetVisible(int id, int visible);
void SetEnabled(int id, int enabled);
void SetColor(int id, float r, float g, float b, float a);
void SetOptions(int id, const char* options);
void WindowLayout(int window, float width, float height, int anchor, int floating);
void SetTab(int window, int tab);
int GetTab(int window);
void SetText(int id, const char* text);  // a control's text or a window's title
void ShowWindow(int window, int mode);   // 1 show, 0 hide, -1 toggle
bool WindowVisible(int window);

// Valid only inside draw callbacks (HUD canvas is set up there).
void DrawRect(float x, float y, float w, float h, float r, float g, float b, float a);
void DrawText(const char* utf8, float x, float y, float scale, float r, float g, float b);

// For menu mods (service v2, see arkml_services.h).
void* Overlay();
void* Style(int which);
void OnClick(void* button, ArkUiFn fn, void* user, const void* owner);
int Items(const void* const* owners, int count, ArkUiItem* out, int max);
void OpenSettings(const void* owner, const char* title);
void SetModal(int open);
int AnyWindowOpen();


}  // namespace ui
