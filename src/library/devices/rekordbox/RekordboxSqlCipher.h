#pragma once

// Private SQLCipher binding shared by the read-only importer and the writer
// that modifies only temporary copies. Never expose its symbols globally.
#ifdef BROCKDJ_HAVE_SQLCIPHER
#include <sqlite3.h>
#include <optional>
#include <QDebug>
#ifdef BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY
#include <dlfcn.h>
#endif
namespace rekordbox::detail {
#define BROCKDJ_SQLCIPHER_FUNCTIONS(X) \
    X(sqlite3_open_v2) X(sqlite3_close) X(sqlite3_exec) X(sqlite3_prepare_v2) \
    X(sqlite3_finalize) X(sqlite3_step) X(sqlite3_bind_text) X(sqlite3_errmsg) X(sqlite3_column_text) \
    X(sqlite3_column_bytes) X(sqlite3_column_int) X(sqlite3_column_int64) \
    X(sqlite3_column_double) X(sqlite3_column_type) \
    X(sqlite3_busy_timeout) X(sqlite3_mprintf) X(sqlite3_free)

struct SqlCipherApi {
#define BROCKDJ_DECLARE_SQLCIPHER_FUNCTION(name) decltype(&::name) name = nullptr;
    BROCKDJ_SQLCIPHER_FUNCTIONS(BROCKDJ_DECLARE_SQLCIPHER_FUNCTION)
#undef BROCKDJ_DECLARE_SQLCIPHER_FUNCTION
};

// On Linux, SQLCipher and the system SQLite (used by Qt's QSQLITE driver)
// export the same sqlite3_* symbols. Linking SQLCipher into the executable
// puts its symbols into the global scope, where libsqlite3 then binds to them
// and mixes two incompatible SQLite implementations (crashing the library
// database at startup). SQLCipher is therefore loaded privately at runtime.
inline const SqlCipherApi* sqlCipherApi()
{
    static const std::optional<SqlCipherApi> api = []() -> std::optional<SqlCipherApi> {
        SqlCipherApi loaded;
#ifdef BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY
        int flags = RTLD_NOW | RTLD_LOCAL;
#if defined(RTLD_DEEPBIND) && !defined(__SANITIZE_ADDRESS__)
        // Keep SQLCipher's own internal calls inside SQLCipher even when a
        // system libsqlite3 is already present in the global scope.
        flags |= RTLD_DEEPBIND;
#endif
        void* handle = dlopen(BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY, flags);
        if (!handle) {
            qWarning("[Rekordbox] Cannot load SQLCipher (%s): %s",
                     BROCKDJ_SQLCIPHER_RUNTIME_LIBRARY, dlerror());
            return std::nullopt;
        }
#define BROCKDJ_RESOLVE_SQLCIPHER_FUNCTION(name)                                   \
        loaded.name = reinterpret_cast<decltype(loaded.name)>(dlsym(handle, #name)); \
        if (!loaded.name) {                                                          \
            qWarning("[Rekordbox] SQLCipher is missing symbol %s", #name);           \
            return std::nullopt;                                                     \
        }
        BROCKDJ_SQLCIPHER_FUNCTIONS(BROCKDJ_RESOLVE_SQLCIPHER_FUNCTION)
#undef BROCKDJ_RESOLVE_SQLCIPHER_FUNCTION
#else
#define BROCKDJ_BIND_SQLCIPHER_FUNCTION(name) loaded.name = &::name;
        BROCKDJ_SQLCIPHER_FUNCTIONS(BROCKDJ_BIND_SQLCIPHER_FUNCTION)
#undef BROCKDJ_BIND_SQLCIPHER_FUNCTION
#endif
        return loaded;
    }();
    return api ? &*api : nullptr;
}

#undef BROCKDJ_SQLCIPHER_FUNCTIONS
inline constexpr const char* cipherKeyPragma =
    "PRAGMA key = 'r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls';";
} // namespace rekordbox::detail
#endif
