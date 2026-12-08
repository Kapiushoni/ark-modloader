// Minimal runtime UMG toolkit: create widgets (optionally copying the look of a live game widget),
// call their BlueprintCallable setters through reflection, and put a widget tree on the viewport.
// Everything here must run on the game thread.
#pragma once
#include <initializer_list>
#include <string>
#include <cstdint>

#include "ue4.h"

namespace umg {

using ue4::UObject;

enum class Vis : uint8_t { Visible = 0, Collapsed = 1, Hidden = 2, HitTestInvisible = 3, SelfHitTestInvisible = 4 };
enum HAlign : uint8_t { HFill = 0, HLeft = 1, HCenter = 2, HRight = 3 };
enum VAlign : uint8_t { VFill = 0, VTop = 1, VCenter = 2, VBottom = 3 };

bool Init();

UObject* Class(const char* name);  // "Button" -> /Script/UMG.Button (cached)

// New widget of `cls`. With `tmpl` its properties (style, font, ...) are copied from that widget,
// minus its parent slot, children and bound events. `outer` defaults to the transient package.
// `root` keeps it from garbage collection (use for the top of a tree nobody else references).
UObject* New(UObject* cls, UObject* tmpl = nullptr, UObject* outer = nullptr, bool root = false);

// Panels
UObject* AddChild(UObject* panel, UObject* child);  // returns the new slot
void ClearChildren(UObject* panel);
int ChildCount(UObject* panel);
UObject* ChildAt(UObject* panel, int i);
UObject* SlotOf(UObject* widget);
UObject* ParentOf(UObject* widget);

// Widgets
void SetVisibility(UObject* w, Vis v);
void SetText(UObject* textBlock, const char* utf8);
void SetTextColor(UObject* textBlock, float r, float g, float b, float a = 1);
void SetFontSize(UObject* textBlock, int size);  // before the widget is first shown
void SetButtonColor(UObject* button, float r, float g, float b, float a);
void SetPreciseTap(UObject* button);             // before first shown: taps only, drags scroll
void SetBorderColor(UObject* border, float r, float g, float b, float a);
void SetBorderPadding(UObject* border, float l, float t, float r, float b);
void SetImageTexture(UObject* image, UObject* texture);  // Image widget: show a UTexture2D
void SetImageTint(UObject* image, float r, float g, float b, float a);

// Slots
void SetPadding(UObject* slot, float l, float t, float r, float b);
void SetFill(UObject* slot, float weight);  // box slot: take a share of the free space
void SetAlign(UObject* slot, HAlign h, VAlign v);
void SetCanvasLayout(UObject* slot, float minX, float minY, float maxX, float maxY,
                     float left, float top, float right, float bottom, float alignX, float alignY);
void CopySlot(UObject* dst, UObject* src);  // same slot class: re-applies every SetXxx(Xxx)
void ScaleCanvasHeight(UObject* canvasSlot, float factor);

// Makes `dst` follow `src`'s render transform, opacity and visibility (what menu animations
// change). Cheap when nothing changed; call every frame.
void Mirror(UObject* dst, UObject* src);

// Any one-parameter UFunction (e.g. a setter not wrapped above).
bool Call1(UObject* obj, const char* fn, const void* arg, size_t size);
template <typename T>
bool Call1(UObject* obj, const char* fn, const T& arg) { return Call1(obj, fn, &arg, sizeof arg); }

// Any UFunction: arguments in parameter order (return value excluded); `ret` receives ReturnValue.
struct Arg { const void* data; size_t size; };
template <typename T>
Arg A(const T& v) { return Arg{&v, sizeof v}; }
bool CallN(UObject* obj, const char* fn, std::initializer_list<Arg> args, void* ret = nullptr, size_t retSize = 0);
float GetFloat(UObject* obj, const char* fn);        // float Getter() const
std::string GetText(UObject* obj, const char* fn);   // FText Getter() const -> UTF-8
void SetTextProp(UObject* obj, const char* fn, const char* utf8);  // void Setter(FText)

// Writes a plain property by name (bool / float / int / color...), or a field of struct properties
// by a dotted path ("WidgetStyle.NormalThumbImage.ImageSize"). Before the widget is first shown.
bool SetProp(UObject* obj, const char* prop, const void* data, size_t size);
template <typename T>
bool SetProp(UObject* obj, const char* prop, const T& v) { return SetProp(obj, prop, &v, sizeof v); }

// Font of `src` (a TextBlock) at `size` into the FSlateFontInfo property `prop` of `dst`, or into
// the field "Font" of its struct property `prop` ("WidgetStyle"). Only the font object, typeface
// and size are copied. Before the widget is first shown.
void CopyFont(UObject* dst, const char* prop, UObject* src, int size, bool inStyle = false);

// Viewport: add (again) / remove a widget tree drawn above the game and its menus.
bool ShowOnViewport(UObject* widget, int zOrder);
void HideFromViewport(UObject* widget);

}  // namespace umg
