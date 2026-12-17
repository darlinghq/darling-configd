/* Copyright (C) 2026 Lubos Dolezel */
#include "read-store.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static CFStringRef copyRouteInterface(int family)
{
    struct sockaddr_storage destination = {0}, local = {0};
    socklen_t addressLength = sizeof(local), destinationLength;
    const void *address;

    if (family == AF_INET) {
        struct sockaddr_in *v4 = (void *)&destination;
        v4->sin_family = AF_INET;
        v4->sin_port = htons(9);
        inet_pton(AF_INET, "192.0.2.1", &v4->sin_addr);
        destinationLength = sizeof(*v4);
        address = &((struct sockaddr_in *)&local)->sin_addr;
    } else {
        struct sockaddr_in6 *v6 = (void *)&destination;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(9);
        inet_pton(AF_INET6, "2001:db8::1", &v6->sin6_addr);
        destinationLength = sizeof(*v6);
        address = &((struct sockaddr_in6 *)&local)->sin6_addr;
    }
#ifndef __linux__
    ((struct sockaddr *)&destination)->sa_len = destinationLength;
#endif

    int socketFD = socket(family, SOCK_DGRAM, 0);
    if (socketFD < 0)
        return NULL;
    int status = connect(socketFD, (struct sockaddr *)&destination, destinationLength);
    if (status == 0)
        status = getsockname(socketFD, (struct sockaddr *)&local, &addressLength);
    close(socketFD);
    if (status != 0)
        return NULL;

    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces) != 0)
        return NULL;

    CFStringRef result = NULL;
    for (struct ifaddrs *interface = interfaces; interface != NULL; interface = interface->ifa_next) {
        const struct sockaddr *candidate = interface->ifa_addr;
        if (!candidate || candidate->sa_family != family ||
            !(interface->ifa_flags & IFF_UP) || (interface->ifa_flags & IFF_LOOPBACK))
            continue;

        int match;
        if (family == AF_INET) {
            const struct sockaddr_in *v4 = (const void *)candidate;
            match = memcmp(address, &v4->sin_addr, sizeof(v4->sin_addr));
        } else {
            const struct sockaddr_in6 *v6 = (const void *)candidate;
            match = memcmp(address, &v6->sin6_addr, sizeof(v6->sin6_addr));
        }
        if (!match) {
            result = CFStringCreateWithCString(NULL, interface->ifa_name, kCFStringEncodingUTF8);
            break;
        }
    }

    freeifaddrs(interfaces);
    return result;
}

CFPropertyListRef copyHostNetworkValue(CFStringRef key)
{
    int family;
    if (CFEqual(key, CFSTR("State:/Network/Global/IPv4")))
        family = AF_INET;
    else if (CFEqual(key, CFSTR("State:/Network/Global/IPv6")))
        family = AF_INET6;
    else
        return NULL;

    CFStringRef interface = copyRouteInterface(family);
    if (!interface)
        return NULL;
    const void *interfaceKey = CFSTR("PrimaryInterface");
    const void *interfaceValue = interface;
    CFDictionaryRef value = CFDictionaryCreate(NULL, &interfaceKey, &interfaceValue, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(interface);
    return value;
}

CFDictionaryRef copyHostNetworkState(void)
{
    CFMutableDictionaryRef snapshot = CFDictionaryCreateMutable(NULL, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!snapshot)
        return NULL;
    CFStringRef keys[] = {CFSTR("State:/Network/Global/IPv4"), CFSTR("State:/Network/Global/IPv6")};
    for (size_t index = 0; index < sizeof(keys) / sizeof(*keys); ++index) {
        CFPropertyListRef value = copyHostNetworkValue(keys[index]);
        if (value) {
            CFDictionarySetValue(snapshot, keys[index], value);
            CFRelease(value);
        }
    }
    return snapshot;
}

static char *copyUTF8(CFStringRef input)
{
    CFIndex bytes = CFStringGetMaximumSizeForEncoding(CFStringGetLength(input), kCFStringEncodingUTF8);
    if (bytes < 0)
        return NULL;
    char *result = malloc((size_t)bytes + 1);
    if (result && !CFStringGetCString(input, result, bytes + 1, kCFStringEncodingUTF8)) {
        free(result);
        result = NULL;
    }
    return result;
}

struct keyQuery {
    CFMutableArrayRef keys;
    CFStringRef literal;
    regex_t *regex;
    Boolean failed;
};

static void matchKey(const void *key, const void *value, void *context)
{
    (void)value;
    struct keyQuery *query = context;
    if (query->regex) {
        char *name = copyUTF8(key);
        if (!name) {
            query->failed = true;
            return;
        }
        int status = regexec(query->regex, name, 0, NULL, 0);
        free(name);
        if (status == 0)
            CFArrayAppendValue(query->keys, key);
        else if (status != REG_NOMATCH)
            query->failed = true;
    } else if (CFStringHasPrefix(key, query->literal)) {
        CFArrayAppendValue(query->keys, key);
    }
}

CFArrayRef copyStoreKeys(CFDictionaryRef snapshot, CFStringRef pattern, Boolean regex)
{
    regex_t expression;
    if (regex) {
        char *utf8 = copyUTF8(pattern);
        if (!utf8)
            return NULL;
        int status = regcomp(&expression, utf8, REG_EXTENDED | REG_NOSUB);
        free(utf8);
        if (status)
            return NULL;
    }

    struct keyQuery query = {
        .keys = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks),
        .literal = pattern,
        .regex = regex ? &expression : NULL
    };
    if (query.keys)
        CFDictionaryApplyFunction(snapshot, matchKey, &query);

    if (regex)
        regfree(&expression);
    if (query.failed) {
        CFRelease(query.keys);
        return NULL;
    }
    return query.keys;
}

static void addKnownKeys(CFDictionaryRef snapshot, CFMutableDictionaryRef result, CFArrayRef keys)
{
    for (CFIndex index = 0; keys && index < CFArrayGetCount(keys); ++index) {
        CFStringRef key = CFArrayGetValueAtIndex(keys, index);
        CFTypeRef value = CFDictionaryGetValue(snapshot, key);
        if (value)
            CFDictionarySetValue(result, key, value);
    }
}

CFDictionaryRef copyStoreMatches(CFDictionaryRef snapshot, CFArrayRef keys, CFArrayRef patterns)
{
    CFMutableDictionaryRef result = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!result)
        return NULL;

    addKnownKeys(snapshot, result, keys);
    for (CFIndex index = 0; patterns && index < CFArrayGetCount(patterns); ++index) {
        CFArrayRef matches = copyStoreKeys(snapshot, CFArrayGetValueAtIndex(patterns, index), true);
        if (!matches) {
            CFRelease(result);
            return NULL;
        }
        addKnownKeys(snapshot, result, matches);
        CFRelease(matches);
    }
    return result;
}
