/* Copyright (C) 2026 Lubos Dolezel */
#include <CoreFoundation/CFData.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <mach/mach.h>
#include <mach/notify.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <string.h>

#include "config-readServer.h"
#include "read-store.h"

struct storeSession {
    mach_port_t request;
    mach_port_t notification;
};
static struct storeSession sessions[256];
static mach_port_t bootstrapService;
static mach_port_t receivers;

static void closeSession(struct storeSession *session)
{
    if (MACH_PORT_VALID(session->request))
        mach_port_destroy(mach_task_self(), session->request);
    if (MACH_PORT_VALID(session->notification))
        mach_port_destroy(mach_task_self(), session->notification);
    *session = (struct storeSession){0};
}

static Boolean hasSession(mach_port_t request)
{
    for (size_t index = 0; index < sizeof(sessions) / sizeof(*sessions); ++index) {
        if (sessions[index].request == request)
            return true;
    }
    return false;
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
    xmlDataOut_t *data, mach_msg_type_number_t *dataCount, int *newInstance, int *status,
    audit_token_t audit)
{
    (void)audit;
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
    int regex, xmlDataOut_t *output, mach_msg_type_number_t *outputCount, int *status,
    audit_token_t audit)
{
    (void)audit;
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
        *status = keys ? writePropertyList(keys, output, outputCount) :
            (snapshot ? kSCStatusInvalidArgument : kSCStatusFailed);
        if (keys)
            CFRelease(keys);
        if (snapshot)
            CFRelease(snapshot);
    }
    if (pattern)
        CFRelease(pattern);
    return KERN_SUCCESS;
}

kern_return_t _configget_m(mach_port_t server, xmlData_t keyData, mach_msg_type_number_t keyCount,
    xmlData_t patternData, mach_msg_type_number_t patternCount, xmlDataOut_t *output,
    mach_msg_type_number_t *outputCount, int *status, audit_token_t audit)
{
    (void)audit;
    CFPropertyListRef keys = consumePropertyList(keyData, keyCount);
    CFPropertyListRef patterns = consumePropertyList(patternData, patternCount);
    *output = NULL;
    *outputCount = 0;
    if (!hasSession(server)) {
        *status = kSCStatusNoStoreSession;
    } else if ((keyCount && !isStringArray(keys)) || (patternCount && !isStringArray(patterns))) {
        *status = kSCStatusInvalidArgument;
    } else {
        CFDictionaryRef snapshot = copyHostNetworkState();
        CFDictionaryRef values = snapshot ? copyStoreMatches(snapshot, keys, patterns) : NULL;
        *status = values ? writePropertyList(values, output, outputCount) :
            (snapshot ? kSCStatusInvalidArgument : kSCStatusFailed);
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

static boolean_t receiveRequest(mach_msg_header_t *request, mach_msg_header_t *reply)
{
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
