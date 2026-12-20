#pragma once
#include <stdint.h>

#ifdef _WIN32
#define CE_EXPORT __declspec(dllexport)
#else
#define CE_EXPORT __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif

// Synchronous UTF-8 JSON. Host is valid only during the call.
// Copy callback results before issuing another request.
typedef struct {
    uint32_t abi;
    void* context;
    const char* (*request)(void* context, const char* method, const char* arguments);
} CE_Host;
typedef const char* (*CE_Entry)(const CE_Host*, const char*, const char*);
#ifdef CE_PLUGIN
// The result belongs to the plugin until its next invocation.
CE_EXPORT const char* casio_plugin_v1(const CE_Host*, const char* method, const char* arguments);
#endif
#ifdef __cplusplus
}
#endif
