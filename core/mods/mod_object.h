/* core/mods/mod_object.h - whether a mod's compiled object may be trusted.
 *
 * The loader compiles a mod into `.build/<game>/<id>` plus the platform
 * extension and stamps the build key beside it. The stamp is
 *
 *   <64 hex digits of the build key>
 *   object<ext> <bytes>
 *
 * where <ext> is the platform's object extension and <bytes> the object's
 * size. The object reaches the device before the stamp is written
 * (openpete_mod_object_publish), so a stamp that survives a power loss
 * describes an object that survived it. A stamp of the first line alone was
 * written with no such order; its object is recompiled once. The build key
 * stays the file's first 64 bytes, which is all an engine that knows only
 * the one-line form reads. Engine-internal (mod_loader.c). */
#ifndef OPENPETE_MOD_OBJECT_H
#define OPENPETE_MOD_OBJECT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The platform's shared-object extension. */
#ifdef _WIN32
#define MOD_DL_EXT ".dll"
#else
#define MOD_DL_EXT ".so"
#endif

/** @brief A stamp file's content. */
typedef struct {
    char      key[65]; /**< The build key; empty when the file does not open. */
    long long size;    /**< The recorded object size for this platform, -1 when the stamp records none. */
} openpete_mod_stamp_t;

/** @brief How far a cached object answers for a build key. */
typedef enum {
    MOD_OBJECT_STALE = 0, /**< Absent, damaged, of another size than recorded, or stamped with another key. */
    MOD_OBJECT_UNPROVEN,  /**< The key matches and nothing looks wrong, but the stamp records no size. */
    MOD_OBJECT_CURRENT,   /**< The key and the recorded size match. */
} openpete_mod_object_state_t;

/** @brief Read a stamp file of either form.
 *
 * @param path The stamp file.
 * @param out Receives the content. */
void openpete_mod_stamp_read(const char* path, openpete_mod_stamp_t* out);

/** @brief Write a stamp file, flushed to the device before it replaces the old one.
 *
 * @param path The stamp file.
 * @param key The build key.
 * @param size The object's size, or -1 to write the key alone.
 * @return 0, or -1 with the old stamp in place. */
int openpete_mod_stamp_write(const char* path, const char* key, long long size);

/** @brief Report whether an object file is missing, empty or cut short.
 *
 * On Linux the program headers of a 64-bit ELF object are read: a loaded
 * segment that ends past the end of the file is a truncation, which dlopen
 * may answer with SIGBUS instead of an error. Elsewhere only the size is
 * tested, since LoadLibrary refuses a cut image itself.
 * @param path The object.
 * @param why Receives the reason, for a log line; untouched when sound.
 * @param cap Size of @p why.
 * @return 1 when the object cannot be loaded, else 0. */
int openpete_mod_object_damaged(const char* path, char* why, size_t cap);

/** @brief Classify a cached object against a build key.
 *
 * A current object costs one stat and one read of the stamp; the object
 * itself is opened only when the stamp records no size. An object whose
 * key matches but which is damaged or of another size is logged.
 * @param id The mod id, for the log line.
 * @param object The object's path.
 * @param stamp The stamp's path.
 * @param key The build key wanted.
 * @return The state. */
openpete_mod_object_state_t openpete_mod_object_state(const char* id, const char* object,
                                                      const char* stamp, const char* key);

/** @brief Put a freshly compiled object in place, then stamp it.
 *
 * The object is copied over @p object through a flushed temporary and a
 * rename, and only then is the stamp written. A stamp of another key is
 * removed first, so no order of a crash or a failed write leaves the new
 * object beside the old key. @p built is removed in every case.
 * @param built The compiler's output, in the same directory.
 * @param object The object's path.
 * @param stamp The stamp's path.
 * @param key The build key @p built was compiled under.
 * @return 0 when @p object holds the new object, stamped or not; -1 with
 *         the previous object in place. */
int openpete_mod_object_publish(const char* built, const char* object,
                                const char* stamp, const char* key);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_OBJECT_H */
