/* Copyright (C) 2026 Lubos Dolezel */
#include "read-store.h"

#include <CoreFoundation/CFNumber.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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

#define ROUTE_ROUNDUP(length) \
    ((length) > 0 ? (1 + (((length) - 1) | (sizeof(uint32_t) - 1))) : sizeof(uint32_t))

/*
 * The default router of a family and the interface it is reached through, asked from the routing
 * socket (route(4)) as RTM_GET of the unspecified address. Fails when there is no default route or
 * the route has no gateway.
 */
static Boolean copyDefaultRouter(int family, CFStringRef *router, CFStringRef *interfaceName)
{
    union {
        struct rt_msghdr header;
        char bytes[sizeof(struct rt_msghdr) + 512];
    } message;
    size_t destinationLength = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    static int sequence;
    int fd = socket(PF_ROUTE, SOCK_RAW, family);
    if (fd < 0)
        return false;

    memset(&message, 0, sizeof(message));
    char *cursor = message.bytes + sizeof(struct rt_msghdr);
    struct sockaddr *destination = (struct sockaddr *)cursor;
    destination->sa_len = destinationLength;
    destination->sa_family = family;
    cursor += ROUTE_ROUNDUP(destinationLength);
    struct sockaddr_dl *link = (struct sockaddr_dl *)cursor;
    link->sdl_len = sizeof(*link);
    link->sdl_family = AF_LINK;
    cursor += ROUTE_ROUNDUP(sizeof(*link));

    int seq = __sync_add_and_fetch(&sequence, 1);
    message.header.rtm_msglen = cursor - message.bytes;
    message.header.rtm_version = RTM_VERSION;
    message.header.rtm_type = RTM_GET;
    message.header.rtm_addrs = RTA_DST | RTA_IFP;
    message.header.rtm_pid = getpid();
    message.header.rtm_seq = seq;

    Boolean found = false;
    if (write(fd, &message, message.header.rtm_msglen) == message.header.rtm_msglen) {
        /* A routing socket also gets the messages of other processes; wait for our answer. */
        struct pollfd poller = { .fd = fd, .events = POLLIN };
        while (!found && poll(&poller, 1, 1000) == 1) {
            ssize_t length = read(fd, &message, sizeof(message));
            if (length < (ssize_t)sizeof(struct rt_msghdr))
                break;
            if (message.header.rtm_type != RTM_GET || message.header.rtm_seq != seq ||
                message.header.rtm_pid != getpid())
                continue;
            if (message.header.rtm_errno != 0 || !(message.header.rtm_flags & RTF_GATEWAY))
                break;

            const struct sockaddr *gateway = NULL;
            const struct sockaddr_dl *interface = NULL;
            char *end = message.bytes + length;
            cursor = message.bytes + sizeof(struct rt_msghdr);
            for (int index = 0; index < RTAX_MAX && cursor < end; ++index) {
                if (!(message.header.rtm_addrs & (1 << index)))
                    continue;
                const struct sockaddr *address = (const struct sockaddr *)cursor;
                if (cursor + ROUTE_ROUNDUP(address->sa_len) > end)
                    break;
                if (index == RTAX_GATEWAY)
                    gateway = address;
                else if (index == RTAX_IFP && address->sa_family == AF_LINK)
                    interface = (const struct sockaddr_dl *)address;
                cursor += ROUTE_ROUNDUP(address->sa_len);
            }
            if (!gateway || gateway->sa_family != family || !interface || !interface->sdl_nlen ||
                interface->sdl_nlen >= IFNAMSIZ)
                break;

            char text[INET6_ADDRSTRLEN];
            if (family == AF_INET) {
                inet_ntop(AF_INET, &((const struct sockaddr_in *)gateway)->sin_addr, text, sizeof(text));
            } else {
                struct in6_addr address = ((const struct sockaddr_in6 *)gateway)->sin6_addr;
                /* the kernel form of a link-local address carries the scope in bytes 2 and 3 */
                if (IN6_IS_ADDR_LINKLOCAL(&address))
                    address.s6_addr[2] = address.s6_addr[3] = 0;
                inet_ntop(AF_INET6, &address, text, sizeof(text));
            }
            char name[IFNAMSIZ];
            memcpy(name, interface->sdl_data, interface->sdl_nlen);
            name[interface->sdl_nlen] = 0;
            *router = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
            *interfaceName = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
            found = *router && *interfaceName;
            if (!found) {
                if (*router)
                    CFRelease(*router);
                if (*interfaceName)
                    CFRelease(*interfaceName);
            }
        }
    }
    close(fd);
    return found;
}

/* The mutable dictionary of a key in the snapshot, created when missing. */
static CFMutableDictionaryRef entity(CFMutableDictionaryRef snapshot, CFStringRef key)
{
    CFMutableDictionaryRef value = (CFMutableDictionaryRef)CFDictionaryGetValue(snapshot, key);
    if (!value) {
        value = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(snapshot, key, value);
        CFRelease(value);
    }
    return value;
}

static CFMutableDictionaryRef keyedEntity(CFMutableDictionaryRef snapshot, CFStringRef format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    CFStringRef key = CFStringCreateWithFormatAndArguments(NULL, NULL, format, arguments);
    va_end(arguments);
    CFMutableDictionaryRef value = entity(snapshot, key);
    CFRelease(key);
    return value;
}

static void appendValue(CFMutableDictionaryRef dictionary, CFStringRef property, CFTypeRef value)
{
    CFMutableArrayRef array = (CFMutableArrayRef)CFDictionaryGetValue(dictionary, property);
    if (!array) {
        array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        CFDictionarySetValue(dictionary, property, array);
        CFRelease(array);
    }
    CFArrayAppendValue(array, value);
}

static void appendAddress(CFMutableDictionaryRef dictionary, CFStringRef property, const struct sockaddr *address)
{
    char text[INET6_ADDRSTRLEN];
    const void *bytes = address->sa_family == AF_INET ?
        (const void *)&((const struct sockaddr_in *)address)->sin_addr :
        (const void *)&((const struct sockaddr_in6 *)address)->sin6_addr;
    if (!inet_ntop(address->sa_family, bytes, text, sizeof(text)))
        return;
    CFStringRef string = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
    if (string) {
        appendValue(dictionary, property, string);
        CFRelease(string);
    }
}

static void appendNumber(CFMutableDictionaryRef dictionary, CFStringRef property, int value)
{
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &value);
    appendValue(dictionary, property, number);
    CFRelease(number);
}

static int prefixLength(const struct sockaddr_in6 *mask)
{
    int length = 0;
    for (size_t index = 0; index < sizeof(mask->sin6_addr); ++index) {
        uint8_t byte = mask->sin6_addr.s6_addr[index];
        while (byte & 0x80) {
            ++length;
            byte <<= 1;
        }
        if (byte || mask->sin6_addr.s6_addr[index] != 0xff)
            break;
    }
    return length;
}

/*
 * The host has no network services, so every interface with an address becomes one. Its ID has the
 * form of a UUID, like the IDs of configured services, and is derived from the interface name so that
 * it stays the same while the interface exists.
 */
static CFStringRef copyServiceID(CFStringRef interfaceName)
{
    char name[IFNAMSIZ];
    if (!CFStringGetCString(interfaceName, name, sizeof(name), kCFStringEncodingUTF8))
        return NULL;
    uint64_t halves[2] = { 0xcbf29ce484222325ULL, 0x84222325cbf29ce4ULL };
    for (int half = 0; half < 2; ++half) {
        for (const char *cursor = name; *cursor; ++cursor) {
            halves[half] ^= (uint8_t)*cursor;
            halves[half] *= 0x100000001b3ULL;
        }
    }
    /* version 4 and variant 1 bits, as in random UUIDs */
    halves[0] = (halves[0] & ~0xf000ULL) | 0x4000ULL;
    halves[1] = (halves[1] & ~(0xc000ULL << 48)) | (0x8000ULL << 48);
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("%08X-%04X-%04X-%04X-%012llX"),
        (unsigned)(halves[0] >> 32), (unsigned)(halves[0] >> 16) & 0xffff, (unsigned)halves[0] & 0xffff,
        (unsigned)(halves[1] >> 48), (unsigned long long)(halves[1] & 0xffffffffffffULL));
}

/* The DNS configuration of the host resolver, as the DNS entity of a service. */
static CFDictionaryRef copyResolverConfiguration(void)
{
    FILE *file = fopen("/etc/resolv.conf", "r");
    if (!file)
        return NULL;
    CFMutableDictionaryRef dns = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    char line[1024];
    while (fgets(line, sizeof(line), file)) {
        char *save = NULL;
        char *word = strtok_r(line, " \t\r\n", &save);
        if (!word)
            continue;
        Boolean server = !strcmp(word, "nameserver"), domain = !strcmp(word, "domain"), search = !strcmp(word, "search");
        if (!server && !domain && !search)
            continue;
        if (search)
            CFDictionaryRemoveValue(dns, CFSTR("SearchDomains"));
        while ((word = strtok_r(NULL, " \t\r\n", &save)) != NULL && *word != '#' && *word != ';') {
            CFStringRef value = CFStringCreateWithCString(NULL, word, kCFStringEncodingUTF8);
            if (!value)
                continue;
            if (server)
                appendValue(dns, CFSTR("ServerAddresses"), value);
            else if (domain)
                CFDictionarySetValue(dns, CFSTR("DomainName"), value);
            else
                appendValue(dns, CFSTR("SearchDomains"), value);
            CFRelease(value);
            if (!search)
                break;
        }
    }
    fclose(file);
    if (!CFDictionaryContainsKey(dns, CFSTR("ServerAddresses"))) {
        CFRelease(dns);
        return NULL;
    }
    return dns;
}

/*
 * The global state of a family: the interface that the route to a remote address uses, its service,
 * and the default router when the default route goes through that interface.
 */
static void addGlobalState(CFMutableDictionaryRef snapshot, int family, CFMutableArrayRef order)
{
    CFStringRef interfaceName = copyRouteInterface(family);
    if (!interfaceName)
        return;
    CFMutableDictionaryRef global = entity(snapshot,
        family == AF_INET ? CFSTR("State:/Network/Global/IPv4") : CFSTR("State:/Network/Global/IPv6"));
    CFDictionarySetValue(global, CFSTR("PrimaryInterface"), interfaceName);

    CFStringRef serviceID = copyServiceID(interfaceName);
    if (serviceID) {
        CFDictionarySetValue(global, CFSTR("PrimaryService"), serviceID);
        if (!CFArrayContainsValue(order, CFRangeMake(0, CFArrayGetCount(order)), serviceID))
            CFArrayAppendValue(order, serviceID);
    }

    CFStringRef router = NULL, routeInterface = NULL;
    if (copyDefaultRouter(family, &router, &routeInterface)) {
        if (CFEqual(routeInterface, interfaceName)) {
            CFDictionarySetValue(global, CFSTR("Router"), router);
            if (serviceID)
                CFDictionarySetValue(keyedEntity(snapshot, CFSTR("State:/Network/Service/%@/%s"), serviceID,
                    family == AF_INET ? "IPv4" : "IPv6"), CFSTR("Router"), router);
        }
        CFRelease(router);
        CFRelease(routeInterface);
    }
    if (serviceID)
        CFRelease(serviceID);
    CFRelease(interfaceName);
}

/*
 * The host network state in the keys and entities configd publishes: the interfaces with their links
 * and addresses (State:/Network/Interface), one service per interface that has an address
 * (Setup: and State:/Network/Service), the service order with the primary services first, and the
 * global state (State:/Network/Global).
 */
CFDictionaryRef copyHostNetworkState(void)
{
    CFMutableDictionaryRef snapshot = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!snapshot)
        return NULL;
    CFMutableArrayRef names = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFMutableArrayRef order = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

    struct ifaddrs *interfaces = NULL;
    if (getifaddrs(&interfaces) != 0)
        interfaces = NULL;
    for (struct ifaddrs *interface = interfaces; interface != NULL; interface = interface->ifa_next) {
        CFStringRef name = CFStringCreateWithCString(NULL, interface->ifa_name, kCFStringEncodingUTF8);
        if (!name)
            continue;
        if (!CFArrayContainsValue(names, CFRangeMake(0, CFArrayGetCount(names)), name)) {
            CFArrayAppendValue(names, name);
            if (!(interface->ifa_flags & IFF_LOOPBACK))
                CFDictionarySetValue(keyedEntity(snapshot, CFSTR("State:/Network/Interface/%@/Link"), name),
                    CFSTR("Active"), (interface->ifa_flags & IFF_RUNNING) ? kCFBooleanTrue : kCFBooleanFalse);
        }

        const struct sockaddr *address = interface->ifa_addr;
        int family = address ? address->sa_family : AF_UNSPEC;
        if ((family == AF_INET || family == AF_INET6) && (interface->ifa_flags & IFF_UP)) {
            Boolean v4 = family == AF_INET;
            const char *entityName = v4 ? "IPv4" : "IPv6";
            CFMutableDictionaryRef state = keyedEntity(snapshot, CFSTR("State:/Network/Interface/%@/%s"), name, entityName);
            appendAddress(state, CFSTR("Addresses"), address);
            if (v4 && interface->ifa_netmask)
                appendAddress(state, CFSTR("SubnetMasks"), interface->ifa_netmask);
            if (v4 && (interface->ifa_flags & IFF_BROADCAST) && interface->ifa_broadaddr)
                appendAddress(state, CFSTR("BroadcastAddresses"), interface->ifa_broadaddr);
            int length = (!v4 && interface->ifa_netmask) ?
                prefixLength((const struct sockaddr_in6 *)interface->ifa_netmask) : 128;
            if (!v4)
                appendNumber(state, CFSTR("PrefixLength"), length);

            /* link-local IPv6 addresses belong to the interface, not to its service */
            Boolean linkLocal = !v4 && IN6_IS_ADDR_LINKLOCAL(&((const struct sockaddr_in6 *)address)->sin6_addr);
            CFStringRef serviceID = !(interface->ifa_flags & IFF_LOOPBACK) && !linkLocal ? copyServiceID(name) : NULL;
            if (serviceID) {
                CFMutableDictionaryRef service = keyedEntity(snapshot, CFSTR("State:/Network/Service/%@/%s"), serviceID, entityName);
                CFDictionarySetValue(service, CFSTR("InterfaceName"), name);
                appendAddress(service, CFSTR("Addresses"), address);
                if (v4 && interface->ifa_netmask)
                    appendAddress(service, CFSTR("SubnetMasks"), interface->ifa_netmask);
                if (!v4)
                    appendNumber(service, CFSTR("PrefixLength"), length);

                CFMutableDictionaryRef setup = keyedEntity(snapshot, CFSTR("Setup:/Network/Service/%@/Interface"), serviceID);
                if (!CFDictionaryContainsKey(setup, CFSTR("DeviceName"))) {
                    CFDictionarySetValue(setup, CFSTR("DeviceName"), name);
                    CFDictionarySetValue(setup, CFSTR("UserDefinedName"), name);
                    CFDictionarySetValue(keyedEntity(snapshot, CFSTR("Setup:/Network/Service/%@"), serviceID),
                        CFSTR("UserDefinedName"), name);
                }
                CFRelease(serviceID);
            }
        }
        CFRelease(name);
    }

    /* the interface type of the services, from the link-level addresses */
    for (struct ifaddrs *interface = interfaces; interface != NULL; interface = interface->ifa_next) {
        const struct sockaddr_dl *link = (const struct sockaddr_dl *)interface->ifa_addr;
        if (!link || link->sdl_family != AF_LINK || link->sdl_type != IFT_ETHER)
            continue;
        CFStringRef name = CFStringCreateWithCString(NULL, interface->ifa_name, kCFStringEncodingUTF8);
        CFStringRef serviceID = name ? copyServiceID(name) : NULL;
        if (serviceID) {
            CFStringRef key = CFStringCreateWithFormat(NULL, NULL, CFSTR("Setup:/Network/Service/%@/Interface"), serviceID);
            CFMutableDictionaryRef setup = (CFMutableDictionaryRef)CFDictionaryGetValue(snapshot, key);
            if (setup) {
                CFDictionarySetValue(setup, CFSTR("Type"), CFSTR("Ethernet"));
                CFDictionarySetValue(setup, CFSTR("Hardware"), CFSTR("Ethernet"));
            }
            CFRelease(key);
            CFRelease(serviceID);
        }
        if (name)
            CFRelease(name);
    }
    if (interfaces)
        freeifaddrs(interfaces);

    if (CFArrayGetCount(names))
        CFDictionarySetValue(entity(snapshot, CFSTR("State:/Network/Interface")), CFSTR("Interfaces"), names);

    addGlobalState(snapshot, AF_INET, order);
    addGlobalState(snapshot, AF_INET6, order);

    /* the DNS configuration goes with the primary service */
    CFDictionaryRef dns = CFArrayGetCount(order) ? copyResolverConfiguration() : NULL;
    if (dns) {
        CFStringRef key = CFStringCreateWithFormat(NULL, NULL, CFSTR("State:/Network/Service/%@/DNS"),
            CFArrayGetValueAtIndex(order, 0));
        CFDictionarySetValue(snapshot, key, dns);
        CFRelease(key);
        CFRelease(dns);
    }

    /* the remaining services follow the primary ones in the order the interfaces are listed */
    CFIndex count = CFArrayGetCount(names);
    for (CFIndex index = 0; index < count; ++index) {
        CFStringRef serviceID = copyServiceID(CFArrayGetValueAtIndex(names, index));
        if (!serviceID)
            continue;
        CFStringRef key = CFStringCreateWithFormat(NULL, NULL, CFSTR("Setup:/Network/Service/%@"), serviceID);
        if (CFDictionaryContainsKey(snapshot, key) &&
            !CFArrayContainsValue(order, CFRangeMake(0, CFArrayGetCount(order)), serviceID))
            CFArrayAppendValue(order, serviceID);
        CFRelease(key);
        CFRelease(serviceID);
    }
    if (CFArrayGetCount(order))
        CFDictionarySetValue(entity(snapshot, CFSTR("Setup:/Network/Global/IPv4")), CFSTR("ServiceOrder"), order);

    CFRelease(order);
    CFRelease(names);
    return snapshot;
}

CFPropertyListRef copyHostNetworkValue(CFStringRef key)
{
    CFDictionaryRef snapshot = copyHostNetworkState();
    if (!snapshot)
        return NULL;
    CFPropertyListRef value = CFDictionaryGetValue(snapshot, key);
    if (value)
        value = CFPropertyListCreateDeepCopy(NULL, value, kCFPropertyListImmutable);
    CFRelease(snapshot);
    return value;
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

static Boolean compilePattern(CFStringRef pattern, regex_t *expression)
{
    char *utf8 = copyUTF8(pattern);
    if (!utf8)
        return false;
    /* configd compiles patterns as ASCII and refuses any other character */
    for (const char *byte = utf8; *byte; ++byte) {
        if (*byte & 0x80) {
            free(utf8);
            return false;
        }
    }
    /* A pattern matches a whole key: anchor it as patternCompile() in configd.tproj/pattern.c does. */
    size_t length = strlen(utf8);
    Boolean bounded = length && utf8[length - 1] == '$' && !(length > 1 && utf8[length - 2] == '\\');
    char *anchored = NULL;
    int status = asprintf(&anchored, "%s%s%s", utf8[0] == '^' ? "" : "^", utf8, bounded ? "" : "$");
    free(utf8);
    if (status < 0)
        return false;
    status = regcomp(expression, anchored, REG_EXTENDED | REG_NOSUB);
    free(anchored);
    return status == 0;
}

Boolean isStorePattern(CFTypeRef pattern)
{
    regex_t expression;
    if (CFGetTypeID(pattern) != CFStringGetTypeID() || !compilePattern(pattern, &expression))
        return false;
    regfree(&expression);
    return true;
}

CFIndex countLeadingStorePatterns(CFArrayRef patterns)
{
    CFIndex count = CFArrayGetCount(patterns);
    CFIndex index = 0;
    while (index < count && isStorePattern(CFArrayGetValueAtIndex(patterns, index)))
        ++index;
    return index;
}

CFArrayRef copyStoreKeys(CFDictionaryRef snapshot, CFStringRef pattern, Boolean regex)
{
    regex_t expression;
    if (regex && !compilePattern(pattern, &expression))
        return NULL;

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
        /* As Apple's configd does, leave out a pattern that is no string or no regular expression. */
        CFStringRef pattern = CFArrayGetValueAtIndex(patterns, index);
        CFArrayRef matches = CFGetTypeID(pattern) == CFStringGetTypeID() ? copyStoreKeys(snapshot, pattern, true) : NULL;
        if (!matches)
            continue;
        addKnownKeys(snapshot, result, matches);
        CFRelease(matches);
    }
    return result;
}
