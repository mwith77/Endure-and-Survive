#pragma once

#include <windows.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*LogFn)(const char *text);

typedef struct {
    const char          *name;
    const unsigned char *fixedPattern;
    size_t               fixedPatternLength;
    int                  requireIndexRegister;
    int                  requireDisplacement;
    long long            expectedDisplacement;
    int                  requireContiguous;
    int                  ignoreCache;
} Request;

#define HOOK_FINDER_MAX_SEQUENCE_BYTES 64

typedef struct {
    unsigned char *address;
    unsigned int   rva;
    int            addLength;
    int            sequenceLength;
    int            fromCache;
    int            baseRegister;
    int            indexRegister;
    int            scale;
    long long      displacement;
    int            addDestinationRegister;
    int            storeSourceRegister;

    unsigned char  originalBytes[HOOK_FINDER_MAX_SEQUENCE_BYTES];
    int            originalLength;
} Site;

typedef struct {
    unsigned char *address;
    unsigned int   rva;
    unsigned int   size;
    int            fromCache;
} FunctionSite;

void SetLog(LogFn fn);

void SetCacheFolder(const char *folder);

typedef void (*OriginalBytesFn)(const unsigned char *address, size_t length,
                                unsigned char *out);

void SetOriginalBytesSource(OriginalBytesFn fn);

int ReadGameFileBytes(unsigned int rva, unsigned char *out, size_t length);




int FindFunctionByName(const char *name, const char *signature, FunctionSite *out);

void MarkFunctionVerified(const char *name, const FunctionSite *site);

int Find(const Request *req, Site *out);

void MarkVerified(const Request *req, const Site *site);

void Fail(const char *name, const char *fmt, ...);

int IsDisabled(const char *name);

int EnableLogOnFire(const char *name);

int FunctionContaining(unsigned int rva, unsigned int *beginOut,
                       unsigned int *endOut);

unsigned char *EffectiveAddress(const Site *site,
                                          uint64_t baseValue,
                                          uint64_t indexValue);

#ifdef __cplusplus
}
#endif
