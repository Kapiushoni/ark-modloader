/*
 * Services: how mods offer functionality to each other through the loader (API v4).
 *
 *   api->provide_service("name", &table);   // owned by your library, removed when it unloads
 *   const T* s = (const T*)api->get_service("name");  // NULL if no loaded mod provides it
 *
 * A mod that uses a service should list its provider in mod.json "dependencies", so it is
 * loaded first and reloaded around it. Two services are defined here:
 *
 *   "loader"    provided by the loader itself: the mod list and per-mod settings, for UI mods
 *   "arkml.ui"  provided by the bundled UI mod (mods/arkml_ui): the in-game MODS panel, mod
 *               windows and HUD drawing. The loader forwards the old ui_* / on_draw / on_touch
 *               entries of ArkModAPI to it, so native mods written for API v2/v3 keep working.
 */
#ifndef ARKML_SERVICES_H
#define ARKML_SERVICES_H

#include "arkmod.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ "loader" */
#define ARKML_LOADER_SERVICE_VERSION 2

typedef struct ArkModInfo {
    const char* id;
    const char* name;
    const char* version;
    int enabled;              /* the user's choice (mods.ini) */
    int loaded;               /* running now */
    const char* note;         /* why it is not running / "restart the game to apply" / "" */
    int errors;               /* script errors so far */
    int has_settings;         /* config.ini has settings besides remembered toggles */
    const void* const* owners;/* owner tokens of its loaded parts (what registrations are attributed to) */
    int owner_count;
    /* version 2 */
    const char* description;  /* mod.json "description" */
    const char* authors;      /* mod.json "authors", joined with ", " */
    const char* dir;          /* full path of the mod folder */
    const char* icon;         /* full path of its icon (mod.json "icon", else icon.png if present), or "" */
} ArkModInfo;

typedef struct ArkSettingInfo {
    const char* key;
    const char* value;
    int ranged;               /* the mod declared min / max / step */
    float min, max, step;
} ArkSettingInfo;

typedef struct ArkLoaderService {
    uint32_t version;
    /* Snapshot of all mods (strings valid until the next call). Game thread. Returns the count;
       fills at most `max` entries. */
    int  (*mods)(ArkModInfo* out, int max);
    /* Enables / disables (loads / unloads) a mod by id. Game thread, not from inside a script call. */
    void (*set_enabled)(const char* id, int enabled);
    /* The settings of the mod that owns `owner` (strings valid until the next call). */
    int  (*settings)(const void* owner, ArkSettingInfo* out, int max);
    void (*save_setting)(const void* owner, const char* key, const char* value);
    /* Remembered panel toggles ("toggle.<label>" in the mod's config.ini). */
    void (*restore_toggle)(const void* owner, const char* label, int* value);
    void (*save_toggle)(const void* owner, const char* label, int value);
    /* 1 while script code is running (mods must not be loaded / unloaded then). */
    int  (*busy)(void);
    /* Writes the SDK dump (all game types) to ArkMods/sdk; returns 1 on success. */
    int  (*dump_sdk)(const char* filter);
    /* Owner token of the script whose code is running right now (NULL outside scripts). */
    const void* (*script_owner)(void);
    /* Calls an AngelScript function (asIScriptFunction*) the way the loader calls script code
       (game thread; exceptions are logged against the script). `args` sets the arguments on the
       prepared asIScriptContext*; `ret` (may be NULL) reads the result. Returns 1 on success. */
    int  (*script_call)(void* fn, void (*args)(void* ctx, void* user), void (*ret)(void* ctx, void* user), void* user);
    /* UI language: "en" or "ru" (ArkMods/loader.ini). */
    const char* (*lang)(void);
    /* version 2 */
    /* Looks at the ArkMods folder now (new / changed / removed mods) instead of within 3 s. */
    void (*rescan)(void);
    /* Unloads a mod and moves its folder to ArkMods/.trash/ (not deleted, can be put back).
       Returns 1 on success. Game thread. */
    int  (*remove_mod)(const char* id);
} ArkLoaderService;

/* ------------------------------------------------------------------ "arkml.ui" */
#define ARKML_UI_SERVICE_VERSION 2

/* v2: a toggle or a listed window of a mod (for menu mods). */
typedef struct ArkUiItem {
    int kind;                 /* 0 toggle, 1 window */
    const char* label;        /* toggle label / window title (valid until the next items() call) */
    int* value;               /* toggle value */
    int window;               /* window id */
    const void* owner;
} ArkUiItem;

typedef struct ArkUiService {
    uint32_t version;
    /* Everything takes an owner token: registrations are dropped by remove_owner (the loader
       calls it when a library or script unloads). */
    void (*add_toggle)(const char* label, int* value, const void* owner);
    void (*add_draw)(ArkDrawFn fn, void* user, const void* owner);
    void (*add_touch)(ArkTouchFn fn, void* user, const void* owner);
    void (*remove_owner)(const void* owner);
    void (*draw_rect)(float x, float y, float w, float h, float r, float g, float b, float a);
    void (*draw_text)(const char* ascii, float x, float y, float scale, float r, float g, float b);
    int  (*new_window)(const char* title, const void* owner);
    int  (*add_label)(int window, const char* text);
    int  (*add_button)(int window, const char* text, ArkUiFn fn, void* user);
    int  (*add_check)(int window, const char* label, int* value, ArkUiChangedFn fn, void* user);
    int  (*add_number)(int window, const char* label, float* value, float min, float max, float step,
                       ArkUiChangedFn fn, void* user);
    void (*set_text)(int id, const char* text);
    void (*show_window)(int window, int mode);   /* 1 show, 0 hide, -1 toggle */
    int  (*window_visible)(int window);
    /* ---- v2: what a menu mod (arkml.modmenu) builds on. Game thread. */
    void* (*overlay)(void);       /* UMG CanvasPanel above the game; a new one after the look of the
                                     game was taken from the main menu: rebuild when it changes */
    void* (*style)(int which);    /* hidden widgets with the game's look to copy: 0 button, 1 text,
                                     2 scroll box (NULL until the main menu was seen) */
    void (*on_click)(void* button, ArkUiFn fn, void* user, const void* owner);  /* fn NULL: unbind */
    int  (*items)(const void* const* owners, int count, ArkUiItem* out, int max);
    void (*open_settings)(const void* owner, const char* title);
    void (*set_modal)(int open);  /* a menu screen is open: mod windows close, mod touches wait */
    int  (*any_window_open)(void);
} ArkUiService;

#ifdef __cplusplus
}
#endif
#endif /* ARKML_SERVICES_H */
