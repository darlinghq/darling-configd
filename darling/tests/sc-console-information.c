/* Copyright (C) 2026 Lubos Dolezel */

#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>

extern CFArrayRef SCDynamicStoreCopyConsoleInformation(SCDynamicStoreRef store);

static bool checkStore(SCDynamicStoreRef store, const char* label)
{
    CFPropertyListRef value = SCDynamicStoreCopyValue(store, CFSTR("State:/Users/ConsoleUser"));
    CFTypeRef entry = NULL;
    if (value && CFGetTypeID(value) == CFDictionaryGetTypeID())
        entry = CFDictionaryGetValue(value, CFSTR("SessionInfo"));
    if (entry && CFGetTypeID(entry) != CFArrayGetTypeID())
        entry = NULL;
    CFArrayRef expected = entry ? CFRetain(entry) : NULL;
    if (value)
        CFRelease(value);

    // Check whether a successful copy clears an earlier missing-key error.
    CFArrayRef failure = SCDynamicStoreCopyConsoleInformation((SCDynamicStoreRef) CFSTR("test wrong-kind store"));
    if (failure)
        CFRelease(failure);
    CFArrayRef actual = SCDynamicStoreCopyConsoleInformation(store);
    int status = SCError();
    bool passed = expected
        ? actual && CFGetTypeID(actual) == CFArrayGetTypeID() && CFEqual(actual, expected) && status == kSCStatusOK
        : actual == NULL && status == kSCStatusNoKey;
    printf("%s store: array-match=%d array-present=%d status=%d\n", label, passed, actual != NULL, status);
    if (actual)
        CFRelease(actual);
    if (expected)
        CFRelease(expected);
    return passed;
}

static void* initialThreadError(void* output)
{
    *(int*) output = SCError();
    return NULL;
}

int main(void)
{
    SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("org.darling.probe.console-info.read-only"), NULL, NULL);
    if (!store)
        return 2;
    bool explicitStore = checkStore(store, "Explicit");
    bool defaultStore = checkStore(NULL, "Default");
    CFRelease(store);

    CFArrayRef invalid = SCDynamicStoreCopyConsoleInformation((SCDynamicStoreRef) CFSTR("test wrong-kind store"));
    bool invalidRejected = invalid == NULL && SCError() == kSCStatusNoKey;
    if (invalid)
        CFRelease(invalid);

    int newThread = -1;
    pthread_t thread;
    bool threadLocal = pthread_create(&thread, NULL, initialThreadError, &newThread) == 0 &&
        pthread_join(thread, NULL) == 0 && newThread == kSCStatusOK && SCError() == kSCStatusNoKey;
    printf("wrong-kind store rejected=%d thread status isolated=%d\n", invalidRejected, threadLocal);
    return !(explicitStore && defaultStore && invalidRejected && threadLocal);
}
