/* Private to each library. The public header supplies the version and visibility. */
#ifndef OPTICS_VERSION_H
#define OPTICS_VERSION_H

#define OPTICS_VERSION_STR_IMPL(x) #x
#define OPTICS_VERSION_STR(x) OPTICS_VERSION_STR_IMPL(x)

#define OPTICS_DEFINE_VERSION(prefix, PREFIX)                                                      \
    void prefix##_version(int *major, int *minor, int *patch) {                                    \
        if (major)                                                                                 \
            *major = PREFIX##_VERSION_MAJOR;                                                       \
        if (minor)                                                                                 \
            *minor = PREFIX##_VERSION_MINOR;                                                       \
        if (patch)                                                                                 \
            *patch = PREFIX##_VERSION_PATCH;                                                       \
    }                                                                                              \
    uint32_t prefix##_version_number(void) {                                                       \
        return PREFIX##_VERSION_NUMBER;                                                            \
    }                                                                                              \
    bool prefix##_version_check(int major, int minor, int patch) {                                 \
        return major == PREFIX##_VERSION_MAJOR &&                                                  \
               (minor < PREFIX##_VERSION_MINOR ||                                                  \
                (minor == PREFIX##_VERSION_MINOR && patch <= PREFIX##_VERSION_PATCH));             \
    }                                                                                              \
    const char *prefix##_version_string(void) {                                                    \
        return OPTICS_VERSION_STR(PREFIX##_VERSION_MAJOR) "." OPTICS_VERSION_STR(                  \
            PREFIX##_VERSION_MINOR) "." OPTICS_VERSION_STR(PREFIX##_VERSION_PATCH);                \
    }

#endif
