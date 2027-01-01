/* Copyright (C) 2026 Lubos Dolezel */
#pragma once

#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFPropertyList.h>

/* The caller owns the returned snapshot and query results. */
__attribute__((visibility("hidden"))) CFPropertyListRef copyHostNetworkValue(CFStringRef key);
__attribute__((visibility("hidden"))) CFDictionaryRef copyHostNetworkState(void);
__attribute__((visibility("hidden"))) CFArrayRef copyStoreKeys(CFDictionaryRef snapshot, CFStringRef pattern, Boolean regex);
__attribute__((visibility("hidden"))) Boolean isStorePattern(CFTypeRef pattern);
__attribute__((visibility("hidden"))) Boolean isStorePatternArray(CFTypeRef patterns);
__attribute__((visibility("hidden"))) CFDictionaryRef copyStoreMatches(CFDictionaryRef snapshot, CFArrayRef keys, CFArrayRef patterns);
