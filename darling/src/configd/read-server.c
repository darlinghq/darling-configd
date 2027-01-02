/* Copyright (C) 2026 Lubos Dolezel */
#include <CoreFoundation/CFData.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <mach/mach.h>
#include <mach/notify.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#include "config-readServer.h"
#include "read-store.h"

/*
 * Changes of the host network state are noticed by looking at the snapshot once a second (see
 * checkChanges()), because the state is computed from the host on demand. A session watches keys and
 * patterns like the store of configd does and keeps the keys that changed since the client last asked.
 */
struct storeSession {
    mach_port_t request;
    mach_port_t notification;
    CFMutableArrayRef watchedKeys;
    CFMutableArrayRef watchedPatterns;
    CFDictionaryRef watchedValues;
    CFMutableArrayRef changedKeys;
    mach_port_t notifyPort;
};
static struct storeSession sessions[256];
static mach_port_t bootstrapService;
static mach_port_t receivers;
static mach_port_t tickPort;

#define TICK_MESSAGE_ID 0x7c4e10

static void closeSession(struct storeSession *session)
{
    if (MACH_PORT_VALID(session->request))
        mach_port_destroy(mach_task_self(), session->request);
    if (MACH_PORT_VALID(session->notification))
        mach_port_destroy(mach_task_self(), session->notification);
    if (MACH_PORT_VALID(session->notifyPort))
        mach_port_deallocate(mach_task_self(), session->notifyPort);
    if (session->watchedKeys)
        CFRelease(session->watchedKeys);
    if (session->watchedPatterns)
        CFRelease(session->watchedPatterns);
    if (session->watchedValues)
        CFRelease(session->watchedValues);
    if (session->changedKeys)
        CFRelease(session->changedKeys);
    *session = (struct storeSession){0};
}

static struct storeSession *findSession(mach_port_t request)
{
    for (size_t index = 0; index < sizeof(sessions) / sizeof(*sessions); ++index) {
        if (sessions[index].request == request)
            return &sessions[index];
    }
    return NULL;
}

static Boolean hasSession(mach_port_t request)
{
    return findSession(request) != NULL;
}

static int openSession(mach_port_t *result)
{
    struct storeSession *session = NULL;
    for (size_t index = 0; index < sizeof(sessions) / sizeof(*sessions); ++index) {
        if (!MACH_PORT_VALID(sessions[index].request)) {
            session = &sessions[index];
            break;
        }
    }
    if (!session)
        return kSCStatusFailed;

    mach_port_t task = mach_task_self();
    mach_port_t previous = MACH_PORT_NULL;
    kern_return_t rc = mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &session->request);
    if (rc == KERN_SUCCESS)
        rc = mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &session->notification);
    if (rc == KERN_SUCCESS)
        rc = mach_port_move_member(task, session->request, receivers);
    if (rc == KERN_SUCCESS)
        rc = mach_port_move_member(task, session->notification, receivers);
    if (rc == KERN_SUCCESS)
        rc = mach_port_insert_right(task, session->request, session->request, MACH_MSG_TYPE_MAKE_SEND);
    if (rc == KERN_SUCCESS)
        rc = mach_port_request_notification(task, session->request, MACH_NOTIFY_NO_SENDERS, 1,
            session->notification, MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
    if (MACH_PORT_VALID(previous))
        mach_port_deallocate(task, previous);
    if (rc != KERN_SUCCESS) {
        closeSession(session);
        return kSCStatusFailed;
    }
    *result = session->request;
    return kSCStatusOK;
}

static void releaseInput(const char *data, mach_msg_type_number_t size)
{
    if (size)
        vm_deallocate(mach_task_self(), (vm_address_t)data, size);
}

static CFStringRef consumeString(const char *data, mach_msg_type_number_t size)
{
    if (!size)
        return CFRetain(CFSTR(""));

    /* The client sends UTF-8 bytes. Also accept a trailing C terminator. */
    CFStringRef result = NULL;
    const char *end = memchr(data, 0, size);
    if (!end || end == data + size - 1)
        result = CFStringCreateWithBytes(NULL, (const UInt8 *)data,
            end ? size - 1 : size, kCFStringEncodingUTF8, false);
    releaseInput(data, size);
    return result;
}

static CFPropertyListRef consumePropertyList(const char *data, mach_msg_type_number_t size)
{
    CFPropertyListRef result = NULL;
    if (size) {
        CFDataRef bytes = CFDataCreateWithBytesNoCopy(NULL, (const UInt8 *)data, size, kCFAllocatorNull);
        if (bytes) {
            result = CFPropertyListCreateWithData(NULL, bytes, kCFPropertyListImmutable, NULL, NULL);
            CFRelease(bytes);
        }
    }
    releaseInput(data, size);
    return result;
}

static Boolean isStringArray(CFTypeRef object)
{
    if (!object || CFGetTypeID(object) != CFArrayGetTypeID())
        return false;
    CFArrayRef array = object;
    for (CFIndex index = 0; index < CFArrayGetCount(array); ++index) {
        if (CFGetTypeID(CFArrayGetValueAtIndex(array, index)) != CFStringGetTypeID())
            return false;
    }
    return true;
}

static int writePropertyList(CFPropertyListRef value, xmlDataOut_t *output, mach_msg_type_number_t *size)
{
    CFDataRef bytes = CFPropertyListCreateData(NULL, value, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
    if (!bytes)
        return kSCStatusFailed;
    mach_msg_type_number_t count = (mach_msg_type_number_t)CFDataGetLength(bytes);
    vm_address_t address = 0;
    kern_return_t rc = vm_allocate(mach_task_self(), &address, count, VM_FLAGS_ANYWHERE);
    if (rc == KERN_SUCCESS) {
        memcpy((void *)address, CFDataGetBytePtr(bytes), count);
        *output = (void *)address;
        *size = count;
    }
    CFRelease(bytes);
    return rc == KERN_SUCCESS ? kSCStatusOK : kSCStatusFailed;
}

kern_return_t _configopen(mach_port_t server, xmlData_t name, mach_msg_type_number_t nameCount,
    xmlData_t options, mach_msg_type_number_t optionsCount, mach_port_t *session, int *status,
    audit_token_t audit)
{
    (void)audit;
    CFStringRef client = consumeString(name, nameCount);
    CFPropertyListRef properties = consumePropertyList(options, optionsCount);
    *session = MACH_PORT_NULL;
    if (server != bootstrapService)
        *status = kSCStatusNoStoreSession;
    else if (!client || (optionsCount && (!properties || CFGetTypeID(properties) != CFDictionaryGetTypeID())))
        *status = kSCStatusInvalidArgument;
    else
        *status = openSession(session);
    if (client)
        CFRelease(client);
    if (properties)
        CFRelease(properties);
    return KERN_SUCCESS;
}

kern_return_t _configget(mach_port_t server, xmlData_t key, mach_msg_type_number_t keyCount,
    xmlDataOut_t *data, mach_msg_type_number_t *dataCount, int *newInstance, int *status)
{
    CFStringRef name = consumeString(key, keyCount);
    *newInstance = 0;
    *data = NULL;
    *dataCount = 0;
    if (!hasSession(server)) {
        *status = kSCStatusNoStoreSession;
    } else if (!name) {
        *status = kSCStatusInvalidArgument;
    } else {
        CFPropertyListRef value = copyHostNetworkValue(name);
        *status = value ? writePropertyList(value, data, dataCount) : kSCStatusNoKey;
        if (value)
            CFRelease(value);
    }
    if (name)
        CFRelease(name);
    return KERN_SUCCESS;
}

kern_return_t _configlist(mach_port_t server, xmlData_t key, mach_msg_type_number_t keyCount,
    int regex, xmlDataOut_t *output, mach_msg_type_number_t *outputCount, int *status)
{
    CFStringRef pattern = consumeString(key, keyCount);
    *output = NULL;
    *outputCount = 0;
    if (!hasSession(server)) {
        *status = kSCStatusNoStoreSession;
    } else if (!pattern) {
        *status = kSCStatusInvalidArgument;
    } else {
        CFDictionaryRef snapshot = copyHostNetworkState();
        CFArrayRef keys = snapshot ? copyStoreKeys(snapshot, pattern, regex != 0) : NULL;
        *status = keys ? writePropertyList(keys, output, outputCount) : kSCStatusFailed;
        if (keys)
            CFRelease(keys);
        if (snapshot)
            CFRelease(snapshot);
    }
    if (pattern)
        CFRelease(pattern);
    return KERN_SUCCESS;
}

struct serializeContext {
    CFMutableDictionaryRef result;
    Boolean failed;
};

static void serializeValue(const void *key, const void *value, void *context)
{
    struct serializeContext *serialize = context;
    CFDataRef bytes = CFPropertyListCreateData(NULL, value, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
    if (!bytes) {
        serialize->failed = true;
        return;
    }
    CFDictionarySetValue(serialize->result, key, bytes);
    CFRelease(bytes);
}

/* Each value of a multiple-key reply is serialized on its own, like the values the client sets with configset_m. */
static CFDictionaryRef copySerializedValues(CFDictionaryRef values)
{
    struct serializeContext serialize = {
        .result = CFDictionaryCreateMutable(NULL, CFDictionaryGetCount(values),
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks),
    };
    if (!serialize.result)
        return NULL;
    CFDictionaryApplyFunction(values, serializeValue, &serialize);
    if (serialize.failed) {
        CFRelease(serialize.result);
        return NULL;
    }
    return serialize.result;
}

kern_return_t _configget_m(mach_port_t server, xmlData_t keyData, mach_msg_type_number_t keyCount,
    xmlData_t patternData, mach_msg_type_number_t patternCount, xmlDataOut_t *output,
    mach_msg_type_number_t *outputCount, int *status)
{
    CFPropertyListRef keys = consumePropertyList(keyData, keyCount);
    CFPropertyListRef patterns = consumePropertyList(patternData, patternCount);
    *output = NULL;
    *outputCount = 0;
    if (!hasSession(server)) {
        *status = kSCStatusNoStoreSession;
    } else if ((keyCount && !(keys && CFGetTypeID(keys) == CFArrayGetTypeID())) ||
        (patternCount && !(patterns && CFGetTypeID(patterns) == CFArrayGetTypeID()))) {
        *status = kSCStatusInvalidArgument;
    } else {
        CFDictionaryRef snapshot = copyHostNetworkState();
        CFDictionaryRef values = snapshot ? copyStoreMatches(snapshot, keys, patterns) : NULL;
        CFDictionaryRef serialized = values ? copySerializedValues(values) : NULL;
        *status = serialized ? writePropertyList(serialized, output, outputCount) : kSCStatusFailed;
        if (serialized)
            CFRelease(serialized);
        if (values)
            CFRelease(values);
        if (snapshot)
            CFRelease(snapshot);
    }
    if (keys)
        CFRelease(keys);
    if (patterns)
        CFRelease(patterns);
    return KERN_SUCCESS;
}

/* The values of everything a session watches, or NULL when it watches nothing. */
static CFDictionaryRef copyWatchedValues(struct storeSession *session, CFDictionaryRef snapshot)
{
    CFIndex keys = session->watchedKeys ? CFArrayGetCount(session->watchedKeys) : 0;
    CFIndex patterns = session->watchedPatterns ? CFArrayGetCount(session->watchedPatterns) : 0;
    if (!keys && !patterns)
        return NULL;
    return copyStoreMatches(snapshot, keys ? session->watchedKeys : NULL, patterns ? session->watchedPatterns : NULL);
}

static void startWatching(struct storeSession *session)
{
    CFDictionaryRef snapshot = copyHostNetworkState();
    if (session->watchedValues) {
        CFRelease(session->watchedValues);
        session->watchedValues = NULL;
    }
    if (snapshot) {
        session->watchedValues = copyWatchedValues(session, snapshot);
        CFRelease(snapshot);
    }
}

static void sendNotification(mach_port_t port)
{
    mach_msg_header_t message = {
        .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
        .msgh_size = sizeof(message),
        .msgh_remote_port = port,
        .msgh_local_port = MACH_PORT_NULL,
        .msgh_id = 0,
    };
    /* never wait for a client that does not receive */
    mach_msg(&message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(message), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
}

static void noteChangedKey(struct storeSession *session, CFStringRef key)
{
    if (!session->changedKeys)
        session->changedKeys = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    if (!CFArrayContainsValue(session->changedKeys, CFRangeMake(0, CFArrayGetCount(session->changedKeys)), key))
        CFArrayAppendValue(session->changedKeys, key);
}

struct changeContext {
    struct storeSession *session;
    CFDictionaryRef other;
};

static void noteChangedValue(const void *key, const void *value, void *context)
{
    struct changeContext *change = context;
    const void *other = CFDictionaryGetValue(change->other, key);
    if (!other || !CFEqual(value, other))
        noteChangedKey(change->session, key);
}

static void checkChanges(void)
{
    CFDictionaryRef snapshot = NULL;
    for (size_t index = 0; index < sizeof(sessions) / sizeof(*sessions); ++index) {
        struct storeSession *session = &sessions[index];
        if (!MACH_PORT_VALID(session->request) || !session->watchedValues)
            continue;
        if (!snapshot && !(snapshot = copyHostNetworkState()))
            return;
        CFDictionaryRef values = copyWatchedValues(session, snapshot);
        if (!values)
            continue;
        CFIndex before = session->changedKeys ? CFArrayGetCount(session->changedKeys) : 0;
        struct changeContext previous = { session, values };
        CFDictionaryApplyFunction(session->watchedValues, noteChangedValue, &previous);
        struct changeContext current = { session, session->watchedValues };
        CFDictionaryApplyFunction(values, noteChangedValue, &current);
        CFRelease(session->watchedValues);
        session->watchedValues = values;
        if (session->changedKeys && CFArrayGetCount(session->changedKeys) > before && MACH_PORT_VALID(session->notifyPort))
            sendNotification(session->notifyPort);
    }
    if (snapshot)
        CFRelease(snapshot);
}

static void *tickThread(void *context)
{
    (void)context;
    for (;;) {
        sleep(1);
        mach_msg_header_t tick = {
            .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
            .msgh_size = sizeof(tick),
            .msgh_remote_port = tickPort,
            .msgh_local_port = MACH_PORT_NULL,
            .msgh_id = TICK_MESSAGE_ID,
        };
        mach_msg(&tick, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(tick), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
    }
    return NULL;
}

static int watchKey(struct storeSession *session, CFMutableArrayRef *list, CFStringRef key)
{
    if (!*list)
        *list = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    if (CFArrayContainsValue(*list, CFRangeMake(0, CFArrayGetCount(*list)), key))
        return kSCStatusKeyExists;
    CFArrayAppendValue(*list, key);
    startWatching(session);
    return kSCStatusOK;
}

kern_return_t _notifyadd(mach_port_t server, xmlData_t key, mach_msg_type_number_t keyCount, int isRegex, int *status)
{
    struct storeSession *session = findSession(server);
    CFStringRef name = consumeString(key, keyCount);
    if (!session)
        *status = kSCStatusNoStoreSession;
    else if (!name || (isRegex && !isStorePattern(name)))
        *status = kSCStatusInvalidArgument;
    else
        *status = watchKey(session, isRegex ? &session->watchedPatterns : &session->watchedKeys, name);
    if (name)
        CFRelease(name);
    return KERN_SUCCESS;
}

kern_return_t _notifyremove(mach_port_t server, xmlData_t key, mach_msg_type_number_t keyCount, int isRegex, int *status)
{
    struct storeSession *session = findSession(server);
    CFStringRef name = consumeString(key, keyCount);
    if (!session) {
        *status = kSCStatusNoStoreSession;
    } else if (!name) {
        *status = kSCStatusInvalidArgument;
    } else {
        CFMutableArrayRef list = isRegex ? session->watchedPatterns : session->watchedKeys;
        CFIndex position = list ? CFArrayGetFirstIndexOfValue(list, CFRangeMake(0, CFArrayGetCount(list)), name) : kCFNotFound;
        if (position == kCFNotFound) {
            *status = kSCStatusNoKey;
        } else {
            CFArrayRemoveValueAtIndex(list, position);
            startWatching(session);
            *status = kSCStatusOK;
        }
    }
    if (name)
        CFRelease(name);
    return KERN_SUCCESS;
}

kern_return_t _notifyset(mach_port_t server, xmlData_t keyData, mach_msg_type_number_t keyCount,
    xmlData_t patternData, mach_msg_type_number_t patternCount, int *status)
{
    struct storeSession *session = findSession(server);
    CFPropertyListRef keys = consumePropertyList(keyData, keyCount);
    CFPropertyListRef patterns = consumePropertyList(patternData, patternCount);
    if (!session) {
        *status = kSCStatusNoStoreSession;
    } else if ((keyCount && !isStringArray(keys)) ||
        (patternCount && !(patterns && CFGetTypeID(patterns) == CFArrayGetTypeID()))) {
        *status = kSCStatusInvalidArgument;
    } else {
        /* A broken pattern ends the request: what stands before it has replaced the old watches by then. */
        CFIndex given = patterns ? CFArrayGetCount(patterns) : 0;
        CFIndex usable = patterns ? countLeadingStorePatterns(patterns) : 0;
        if (session->watchedKeys)
            CFRelease(session->watchedKeys);
        if (session->watchedPatterns)
            CFRelease(session->watchedPatterns);
        session->watchedKeys = keys ? CFArrayCreateMutableCopy(NULL, 0, keys) : NULL;
        session->watchedPatterns = patterns ? CFArrayCreateMutableCopy(NULL, 0, patterns) : NULL;
        if (usable < given)
            CFArrayReplaceValues(session->watchedPatterns, CFRangeMake(usable, given - usable), NULL, 0);
        startWatching(session);
        *status = usable < given ? kSCStatusInvalidArgument : kSCStatusOK;
    }
    if (keys)
        CFRelease(keys);
    if (patterns)
        CFRelease(patterns);
    return KERN_SUCCESS;
}

kern_return_t _notifychanges(mach_port_t server, xmlDataOut_t *list, mach_msg_type_number_t *listCount, int *status)
{
    struct storeSession *session = findSession(server);
    *list = NULL;
    *listCount = 0;
    if (!session) {
        *status = kSCStatusNoStoreSession;
    } else {
        CFArrayRef changed = session->changedKeys ? (CFArrayRef)session->changedKeys : CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
        *status = writePropertyList(changed, list, listCount);
        CFRelease(changed);
        session->changedKeys = NULL;
    }
    return KERN_SUCCESS;
}

kern_return_t _notifyviaport(mach_port_t server, mach_port_t port, mach_msg_id_t identifier, int *status)
{
    struct storeSession *session = findSession(server);
    if (!session)
        *status = kSCStatusNoStoreSession;
    else if (MACH_PORT_VALID(session->notifyPort))
        *status = kSCStatusNotifierActive;
    else if (identifier != 0 || !MACH_PORT_VALID(port))
        *status = kSCStatusInvalidArgument;
    else
        *status = kSCStatusOK;
    if (*status != kSCStatusOK) {
        /* the send right came with the request */
        if (MACH_PORT_VALID(port))
            mach_port_deallocate(mach_task_self(), port);
        return KERN_SUCCESS;
    }
    session->notifyPort = port;
    if (session->changedKeys && CFArrayGetCount(session->changedKeys))
        sendNotification(port);
    return KERN_SUCCESS;
}

kern_return_t _notifycancel(mach_port_t server, int *status)
{
    struct storeSession *session = findSession(server);
    if (!session) {
        *status = kSCStatusNoStoreSession;
        return KERN_SUCCESS;
    }
    if (MACH_PORT_VALID(session->notifyPort))
        mach_port_deallocate(mach_task_self(), session->notifyPort);
    session->notifyPort = MACH_PORT_NULL;
    *status = kSCStatusOK;
    return KERN_SUCCESS;
}

static boolean_t receiveRequest(mach_msg_header_t *request, mach_msg_header_t *reply)
{
    if (request->msgh_id == TICK_MESSAGE_ID && request->msgh_local_port == tickPort) {
        checkChanges();
        return false;
    }
    if (request->msgh_id == MACH_NOTIFY_NO_SENDERS) {
        for (size_t index = 0; index < sizeof(sessions) / sizeof(*sessions); ++index) {
            if (sessions[index].notification == request->msgh_local_port) {
                closeSession(&sessions[index]);
                return false;
            }
        }
    }
    return config_server(request, reply);
}

int main(void)
{
    kern_return_t rc = bootstrap_check_in(bootstrap_port, SCD_SERVER, &bootstrapService);
    if (rc == KERN_SUCCESS)
        rc = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &receivers);
    if (rc == KERN_SUCCESS)
        rc = mach_port_move_member(mach_task_self(), bootstrapService, receivers);
    if (rc == KERN_SUCCESS)
        rc = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &tickPort);
    if (rc == KERN_SUCCESS)
        rc = mach_port_insert_right(mach_task_self(), tickPort, tickPort, MACH_MSG_TYPE_MAKE_SEND);
    if (rc == KERN_SUCCESS)
        rc = mach_port_move_member(mach_task_self(), tickPort, receivers);
    if (rc == KERN_SUCCESS) {
        pthread_t thread;
        if (pthread_create(&thread, NULL, tickThread, NULL) == 0)
            pthread_detach(thread);
    }
    if (rc == KERN_SUCCESS) {
        mach_msg_size_t size = sizeof(union __RequestUnion___config_subsystem);
        if (size < sizeof(union __ReplyUnion___config_subsystem))
            size = sizeof(union __ReplyUnion___config_subsystem);
        do {
            rc = mach_msg_server(receiveRequest, size, receivers,
                MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT));
        } while (rc == MACH_RCV_TOO_LARGE || rc == MACH_RCV_INTERRUPTED);
    }
    fprintf(stderr, "configd: %s (%d)\n", mach_error_string(rc), rc);
    return 1;
}
