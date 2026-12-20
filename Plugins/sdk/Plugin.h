#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#define CE_EXPORT __declspec(dllexport)
#else
#define CE_EXPORT __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif

// Synchronous binary blocks. Return 1 on success, 0 to abort.
// Buffers are borrowed for the callback only. Never throw across the ABI.
typedef struct {
    void* context;
    int (*read)(void*, uint8_t* data, size_t size);
    int (*write)(void*, const uint8_t* data, size_t size, uint64_t tag);
} CE_Stream;

// Synchronous UTF-8 JSON. Host is valid only during the call.
// Copy callback results before issuing another request.
typedef struct {
    uint32_t abi;
    void* context;
    const char* (*request)(void* context, const char* method, const char* arguments);
    // Optional tail. Query request("stream.v1", "{}") before accessing.
    const char* (*stream)(void*, const char* method, const char* arguments, const CE_Stream*);
} CE_Host;
typedef const char* (*CE_Entry)(const CE_Host*, const char*, const char*);
#ifdef CE_PLUGIN
// The result belongs to the plugin until its next invocation.
CE_EXPORT const char* casio_plugin_v1(const CE_Host*, const char* method, const char* arguments);
#endif
#ifdef __cplusplus
}
#endif
