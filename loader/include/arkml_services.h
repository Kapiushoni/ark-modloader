/*
 * Services: how mods offer functionality to each other through the loader (API v4).
 *
 *   api->provide_service("name", &table);   // owned by your library, removed when it unloads
 *   const T* s = (const T*)api->get_service("name");  // NULL if no loaded mod provides it
 *
 * A mod that uses a service should list its provider in mod.json "dependencies", so it is
 * loaded first and reloaded around it. These services are defined here:
 *
 *   "loader"    provided by the loader itself: the mod list and per-mod settings, for UI mods
 *   "arkml.ui"  provided by the bundled UI mod (mods/arkml_ui): the in-game MODS panel, mod
 *               windows and HUD drawing. The loader forwards the old ui_* / on_draw / on_touch
 *               entries of ArkModAPI to it, so native mods written for API v2/v3 keep working.
 *   "arkml.i18n" provided by the bundled i18n mod (mods/arkml_i18n): language and translations.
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
    /* Language of mod texts: asks the "arkml.i18n" service, "en" without it. */
    const char* (*lang)(void);
    /* version 2 */
    /* Looks at the ArkMods folder now (new / changed / removed mods) instead of within 3 s. */
    void (*rescan)(void);
    /* Unloads a mod and moves its folder to ArkMods/.trash/ (not deleted, can be put back).
       Returns 1 on success. Game thread. */
    int  (*remove_mod)(const char* id);
} ArkLoaderService;

/* ------------------------------------------------------------------ "arkml.ui" */
#define ARKML_UI_SERVICE_VERSION 3

/* v3: text of an input field, after each change. */
typedef void (*ArkUiTextFn)(void* user, const char* text);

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
    void (*draw_text)(const char* utf8, float x, float y, float scale, float r, float g, float b);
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
    /* ---- v3: more controls, layout, live changes. Any thread unless noted; ids > 0, 0 = failed.
       Values behind pointers belong to the mod: write them any time, the window follows. */
    int  (*add_header)(int window, const char* text);          /* section title */
    int  (*add_separator)(int window);
    int  (*add_spacer)(int window, float height);
    int  (*begin_row)(int window);                             /* next controls side by side ... */
    int  (*end_row)(int window);                               /* ... until here */
    int  (*add_tab)(int window, const char* title);            /* next controls go on this tab; controls
                                                                  before the first tab show on every tab */
    int  (*add_choice)(int window, const char* label, const char* options /* "A|B|C" */, int* index,
                       ArkUiChangedFn fn, void* user);         /* < option >, fn gets the new index */
    int  (*add_slider)(int window, const char* label, float* value, float min, float max, float step,
                       ArkUiChangedFn fn, void* user);
    int  (*add_input)(int window, const char* label, char* buf, int size, ArkUiTextFn fn, void* user);
                                                               /* text field (keyboard); buf holds the text */
    int  (*add_progress)(int window, const char* label, const float* value /* 0..1 */);
    int  (*add_image)(int window, const char* path, float width, float height);  /* PNG/JPG, path in the mod folder */
    void (*remove)(int id);                                    /* a control; a window id: all its controls */
    void (*set_visible)(int id, int visible);
    void (*set_enabled)(int id, int enabled);
    void (*set_color)(int id, float r, float g, float b, float a);  /* text color; a < 0: default */
    void (*set_options)(int id, const char* options);          /* choice */
    /* width/height in UI units (screen is ~1280 wide; 0 = default), anchor 0 center, 1 left, 2 right;
       floating: stays open next to other windows and does not block the game's touches */
    void (*window_layout)(int window, float width, float height, int anchor, int floating);
    void (*set_tab)(int window, int tab);
    int  (*get_tab)(int window);
} ArkUiService;

/* ------------------------------------------------------------------ "arkml.i18n" */
#define ARKML_I18N_SERVICE_VERSION 1

/* Translations, provided by the bundled i18n mod (mods/arkml_i18n). Without it everything stays
   English. Mods write their texts in English and ship translations in their folder:
   lang/<language>.txt with lines "English text = translation". The game's own localization
   (ShooterGame.locres of the current language) is used for texts no mod translates. Game thread. */
typedef struct ArkI18nService {
    uint32_t version;
    /* Language mod texts are shown in: "en", "ru", "de", "pt-BR", "zh-CN"... */
    const char* (*lang)(void);
    /* `text` in the current language, or `text` itself. `owner` (a library base or script owner
       token, may be NULL) makes that mod's own lang file win over the others'. The result stays
       valid for the life of the game. */
    const char* (*tr)(const char* text, const void* owner);
    /* Changes whenever the language or a translation file changes: build your texts again. */
    uint32_t (*revision)(void);
    /* The game's own current language (what ARK shows its texts in). */
    const char* (*game_language)(void);
} ArkI18nService;

#ifdef __cplusplus
}
#endif
#endif /* ARKML_SERVICES_H */
