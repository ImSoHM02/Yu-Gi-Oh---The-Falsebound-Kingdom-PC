/*
 * The port's central settings store (port/docs/display.md, "Settings").
 *
 * One table of typed settings, each with a key ("display.aspect"), a default, a range and a label/group for a menu.
 * Modules register their settings once at start-up (port_display_init registers the display ones) and read them
 * either by key or, in per-frame code, through the generation counter (port_settings_generation changes whenever
 * any value changes, so a consumer compares one integer per frame and re-reads only when it moved).
 *
 * Sources, lowest priority first: default, the settings file (one `key = value` text file next to the executable,
 * yugioh_fk.ini), environment variables (PORT_ + the key in upper case, dots as underscores: PORT_DISPLAY_ASPECT),
 * command-line flags, and the user (a menu calling the setters). Environment and command-line values override the
 * file for the run but are not written back by port_settings_save: the file keeps what the user chose. A setter
 * called by a menu replaces the override and is saved.
 *
 * Keys the file has but no module has registered (yet) are kept and written back unchanged, so a module that
 * registers its settings later still finds its saved values.
 *
 * Not thread-safe: call from the main thread (the game loop and a menu overlay both run there).
 */
#ifndef PORT_SETTINGS_H
#define PORT_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortSettingKind {
    PORT_SETTING_BOOL,   /* 0 / 1 */
    PORT_SETTING_INT,    /* min .. max */
    PORT_SETTING_FLOAT,  /* fmin .. fmax */
    PORT_SETTING_ENUM,   /* index into names (stored and written by name) */
    PORT_SETTING_STRING, /* up to 1023 characters */
} PortSettingKind;

typedef enum PortSettingSource {
    PORT_SETTING_FROM_DEFAULT,
    PORT_SETTING_FROM_FILE,
    PORT_SETTING_FROM_ENV,
    PORT_SETTING_FROM_CLI,
    PORT_SETTING_FROM_USER,
} PortSettingSource;

typedef struct PortSettingDef {
    const char* key;         /* "display.aspect": lower case, a dot between group and name */
    PortSettingKind kind;
    const char* group;       /* menu heading, "Display" */
    const char* label;       /* menu text, "Aspect ratio" */
    int def_int;             /* default of a bool / int / enum (index) */
    float def_float;         /* default of a float */
    const char* def_string;  /* default of a string (NULL = empty) */
    int min, max;            /* range of an int (enums: 0 .. count - 1 from names) */
    float fmin, fmax;        /* range of a float */
    const char* const* names; /* enum value names, NULL terminated */
    const char* help;        /* one line for a tooltip (may be NULL) */
    unsigned flags;          /* PORT_SETTING_* below (an omitted trailing initialiser is 0) */
} PortSettingDef;

/* PortSettingDef.flags */
#define PORT_SETTING_RESTART 0x1u /* read once at start-up: a change applies after the next start (the menu says so) */

/* Registers a setting (the definition must stay valid: static storage). A value waiting from the file is applied.
 * Registering a key twice is ignored. */
void port_settings_define(const PortSettingDef* def);

/* Enumeration for a menu. */
int port_settings_count(void);
const PortSettingDef* port_settings_def_at(int index);
const PortSettingDef* port_settings_find(const char* key); /* NULL if unknown */

/* Typed access by key. Bools, ints and enum indices use the int functions. An unknown key logs once and reads as 0. */
int port_settings_get_int(const char* key);
float port_settings_get_float(const char* key);
const char* port_settings_get_string(const char* key);
const char* port_settings_get_enum_name(const char* key);

/* Setters used by a menu (source USER: saved, replaces an override). Values are clamped to the range. Each returns 1 when
 * the value changed. */
int port_settings_set_int(const char* key, int value);
int port_settings_set_float(const char* key, float value);
int port_settings_set_string(const char* key, const char* value);

/* Sets a value from text (bool: 0 1 true false on off yes no; enum: name or index; numbers). `source` decides whether it
 * is saved (FILE, USER) or only used for this run (ENV, CLI). Returns 1 when set, 0 and a message in err on failure. */
int port_settings_set_text(const char* key, const char* text, PortSettingSource source, char* err, int errlen);

/* Back to the default (source USER, saved). */
void port_settings_reset(const char* key);

PortSettingSource port_settings_source(const char* key);

/* 1 when an environment variable or a command-line flag sets the value for this run (the file's value is kept but not in force;
 * a menu shows such a setting greyed out). */
int port_settings_overridden(const char* key);

/* The environment variable that sets `key` ("display.aspect" -> "PORT_DISPLAY_ASPECT"). */
void port_settings_env_name(const char* key, char* out, int size);

/* Increases whenever any value changes. */
unsigned port_settings_generation(void);

/* The values of the environment variables PORT_<KEY> for every registered setting (call after the definitions). */
void port_settings_apply_env(void);

/* The file: path next to the executable (PORT_SETTINGS overrides, --settings sets it); load before the definitions or after
 * (values for keys not yet registered wait); a missing file is fine. save writes every registered setting with its saved
 * value (never an environment or command-line override), plus the keys read from the file that nobody registered.
 * Both return 1 on success. */
void port_settings_set_path(const char* path);
const char* port_settings_path(void);
int port_settings_load(void);
int port_settings_save(void);
/* 1 when a setting has a saved value that the file does not have yet (a menu or a key changed it since the file was read or
 * written). The game saves the file at exit when this is set. */
int port_settings_dirty(void);

#ifdef __cplusplus
}
#endif

#endif
