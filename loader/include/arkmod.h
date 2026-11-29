/*
 * ArkModLoader public API (C ABI) — ARK Mobile 2.0.29, UE 4.17, arm64.
 *
 * A mod is a folder in
 *   /sdcard/Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/<folder>/
 * with a mod.json (see mods/MANIFEST.md). Native code is listed there under "native":
 *   "native": ["lib/arm64/libmy_mod.so"]
 * Each listed arm64 Android shared library is loaded in order and may export:
 *   const char* ArkMod_Name(void);                 // optional (the manifest's "name" is shown)
 *   int         ArkMod_Init(const ArkModAPI* api); // return 0 on success; without it the
 *                                                  // library is just loaded (a helper)
 *   void        ArkMod_Shutdown(void);             // optional: undo your changes before unload
 *
 * ArkMod_Init and ArkMod_Shutdown run on the game thread. Hook, tick, draw and touch
 * callbacks run on the game thread too; engine calls are safe there.
 *
 * Mods are hot-reloaded when a file in their folder changes (settings *.ini excluded) and can be
 * switched on/off in the in-game MODS panel. Everything a mod registered through this API is
 * removed automatically when it is unloaded. Mods that call inline_hook() cannot be unloaded at
 * runtime (the change applies after a game restart).
 *
 * Paths look like "/Script/Engine.Actor.ReceiveBeginPlay" or
 * "/Game/PrimalEarth/UI/MainMenuUI.MainMenuUI_C.Construct" (all '.' separated,
 * exactly as the loader log prints them). A pattern without a leading '/'
 * matches as a suffix: "Actor.ReceiveBeginPlay".
 */
#ifndef ARKMOD_H
#define ARKMOD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARKMOD_API_VERSION 4

typedef struct UObject UObject;

typedef struct ArkHookCtx {
    UObject* self;    /* object ProcessEvent was called on */
    UObject* func;    /* UFunction */
    void*    params;  /* parameter struct (use property_offset(func, "Name")) */
    void*    user;    /* pointer given at registration */
} ArkHookCtx;

typedef int  (*ArkPreHook)(ArkHookCtx* ctx);   /* return 0 to skip the original call */
typedef void (*ArkPostHook)(ArkHookCtx* ctx);
typedef void (*ArkTask)(void* user);
typedef int  (*ArkObjectVisitor)(UObject* obj, void* user); /* return 0 to stop */
typedef void (*ArkDrawFn)(void* user, float screen_w, float screen_h);
/* phase: 0 = down, 1 = move, 2 = up. Return 1 on "down" to take the touch: its move/up
   events then come to you and the game never sees it. */
typedef int  (*ArkTouchFn)(void* user, int phase, int finger, float x, float y);

/* v3 windows: a button was tapped / a check or number was changed by the user
   (value = 0/1 for a check). Called on the game thread. */
typedef void (*ArkUiFn)(void* user);
typedef void (*ArkUiChangedFn)(void* user, float value);
/* v3: an object of a watched class was created (called on the game thread the frame after). */
typedef void (*ArkObjectFn)(void* user, UObject* obj);

/* FText as laid out by UE 4.17 (opaque, 24 bytes). */
typedef struct ArkText { void* data; void* ref; uint32_t flags; uint32_t pad; } ArkText;

typedef struct ArkModAPI {
    uint32_t    version;
    const char* mods_dir;

    void     (*log)(const char* fmt, ...);
    void*    (*find_symbol)(const char* mangled_name);       /* dlsym in libUE4.so */

    /* objects */
    UObject* (*find_object)(const char* path);              /* "/Script/UMG.TextBlock" */
    int      (*object_name)(UObject* obj, char* buf, int n);
    int      (*object_path)(UObject* obj, char* buf, int n);
    UObject* (*object_class)(UObject* obj);
    int      (*is_a)(UObject* obj, UObject* cls);
    int      (*for_each_object)(UObject* cls, ArkObjectVisitor cb, void* user); /* live instances, no CDOs */
    UObject* (*get_world)(void);

    /* reflection */
    int      (*property_offset)(UObject* struct_or_func, const char* name); /* -1 if missing */
    UObject* (*find_function)(UObject* obj_or_class, const char* name);
    int      (*params_size)(UObject* func);
    void     (*process_event)(UObject* obj, UObject* func, void* params);   /* bypasses hooks */

    /* hooks & scheduling */
    int      (*hook_function)(const char* path, ArkPreHook pre, ArkPostHook post, void* user);
    void     (*run_on_game_thread)(ArkTask task, void* user);
    void     (*on_tick)(ArkTask task, void* user);           /* every frame, game thread */
    void*    (*inline_hook)(void* target, void* replacement);/* returns original or NULL */

    /* helpers (game thread) */
    void     (*make_text)(const char* utf8, ArkText* out);
    int      (*text_to_utf8)(const ArkText* text, char* buf, int n);
    int      (*exec_command)(const char* cmd);               /* via local PlayerController */

    /* ---- v2 (check api->version >= 2) ---- */

    /* Settings from <mod folder>/config.ini ("key = value" lines).
       Missing keys are appended to the file with the default, so users can see what to edit.
       Edits are picked up while the game runs. */
    const char* (*config_string)(const char* key, const char* def);
    int      (*config_int)(const char* key, int def);
    float    (*config_float)(const char* key, float def);

    /* In-game UI (game thread). Coordinates are screen pixels. */
    void     (*ui_toggle)(const char* label, int* value);    /* ON/OFF row in the MODS panel */
    void     (*on_draw)(ArkDrawFn fn, void* user);           /* draw over the HUD every frame */
    void     (*draw_rect)(float x, float y, float w, float h, float r, float g, float b, float a);
    void     (*draw_text)(const char* ascii, float x, float y, float scale, float r, float g, float b);
    void     (*on_touch)(ArkTouchFn fn, void* user);

    /* ---- v3 (check api->version >= 3) ---- */

    /* Windows made of the game's own UI widgets, in the style of the MODS panel. A window is
       listed under your mod in the MODS panel ("OPEN >") and can be shown from code too; only
       one window (or the panel) is open at a time. Controls appear in the order added.
       Ids are > 0 (0 = failure); the window and its controls go away when the mod unloads.
       The values behind checks and numbers are yours: the window shows changes you make. */
    int      (*ui_window)(const char* title);
    int      (*ui_label)(int window, const char* text);
    int      (*ui_button)(int window, const char* text, ArkUiFn fn, void* user);
    int      (*ui_check)(int window, const char* label, int* value, ArkUiChangedFn fn, void* user);
    int      (*ui_number)(int window, const char* label, float* value, float min, float max, float step,
                          ArkUiChangedFn fn, void* user);       /* shown as  label   -  value  +  */
    void     (*ui_set_text)(int id, const char* text);          /* control text or window title */
    void     (*ui_show)(int window, int show);                  /* 1 show, 0 hide, -1 toggle */
    int      (*ui_visible)(int window);

    /* Range and step the SETTINGS window offers for a numeric setting of your ini (without
       it the loader guesses from the value). Every mod with settings gets a "SETTINGS >"
       row in the MODS panel: numbers with -/+, true/false (on/off, yes/no) as ON/OFF. */
    void     (*config_range)(const char* key, float min, float max, float step);

    /* Objects (game thread). on_new_object: fn(user, obj) for every new instance of `cls` (or a
       subclass), the frame after it was created. load_object: find, or load from the game's
       packages ("/Game/.../Dodo_Character_BP.Dodo_Character_BP_C"). spawn_actor: spawn an actor of
       class `cls` at a world position (yaw in degrees); NULL on failure. */
    void     (*on_new_object)(UObject* cls, ArkObjectFn fn, void* user);
    UObject* (*load_object)(const char* path);
    UObject* (*spawn_actor)(UObject* cls, float x, float y, float z, float yaw);

    /* Writes key = value into your ini (other lines and comments are kept). */
    void     (*config_set)(const char* key, const char* value);

    /* ---- v4 (check api->version >= 4) ---- */

    /* Full path of your mod's folder (where mod.json is), for your own data files. */
    const char* (*mod_dir)(void);

    /* The AngelScript engine (asIScriptEngine*, AngelScript 2.39.0) shared by all script mods,
       to give scripts new functions and types: include <angelscript.h> of the same version.
       Everything registered during ArkMod_Init goes into a config group of your library and is
       removed when it unloads (mods whose scripts use it depend on your mod, so they are
       unloaded first). Register only your own types / functions (game types belong to the
       loader). NULL if scripting is unavailable. */
    void*    (*script_engine)(void);

    /* Services: tables of functions mods offer each other by name (see arkml_services.h).
       provide_service(name, NULL) withdraws yours; a service is also withdrawn when the library
       that provided it unloads. get_service returns NULL if nobody provides it. */
    void        (*provide_service)(const char* name, const void* service);
    const void* (*get_service)(const char* name);
} ArkModAPI;

#ifdef __cplusplus
}
#endif
#endif /* ARKMOD_H */
