// Copyright (C) 2026 Lubos Dolezel
//
// The notification routines of the dynamic-store service (com.apple.SystemConfiguration.configd), spoken to
// directly with the MIG stubs of config.defs: a session can watch keys and patterns (set, add, remove), asks
// for the keys that changed (none while nothing changes), registers and cancels one notification port, and the
// status codes of misuse follow SCStatus. A pattern that is no regular expression is refused; a request that
// contains one has by then replaced the keys, and the patterns by those before the broken one (the same on macOS
// 26.7.3 and 10.14.4, seen with SCDynamicStoreSetNotificationKeys and SCDynamicStoreAddWatchedKey).
// The public calls that sit on these routines
// (SCDynamicStoreSetNotificationKeys, SCDynamicStoreCopyNotifiedKeys and a run loop source) behave the same way on
// macOS 26.7.3: an empty notified-keys array and no callback while nothing changes.
// Do not run this program on macOS: it sends configd a pattern of several thousand characters.
//
// Build with the MIG user stubs of the framework, e.g.
//   cc -I<build>/src/external/configd/SystemConfiguration.fproj -I<src>/external/configd/SystemConfiguration.fproj \
//      sc-store-notify.c -framework CoreFoundation -framework SystemConfiguration
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "configUser.c"

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)

static CFDataRef serialize(CFPropertyListRef list)
{
	return CFPropertyListCreateData(NULL, list, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
}

static int notifyAdd(mach_port_t session, CFStringRef key, int regex)
{
	char bytes[8192];
	CFStringGetCString(key, bytes, sizeof(bytes), kCFStringEncodingUTF8);
	int status = -1;
	kern_return_t kr = notifyadd(session, (xmlData_t) bytes, (mach_msg_type_number_t) strlen(bytes), regex, &status);
	return kr == KERN_SUCCESS ? status : -1000 - kr;
}

static int notifyRemove(mach_port_t session, CFStringRef key, int regex)
{
	char bytes[8192];
	CFStringGetCString(key, bytes, sizeof(bytes), kCFStringEncodingUTF8);
	int status = -1;
	kern_return_t kr = notifyremove(session, (xmlData_t) bytes, (mach_msg_type_number_t) strlen(bytes), regex, &status);
	return kr == KERN_SUCCESS ? status : -1000 - kr;
}

static int notifySet(mach_port_t session, CFPropertyListRef keys, CFPropertyListRef patterns)
{
	CFDataRef keyData = serialize(keys), patternData = serialize(patterns);
	int status = -1;
	kern_return_t kr = notifyset(session, (xmlData_t) CFDataGetBytePtr(keyData), (mach_msg_type_number_t) CFDataGetLength(keyData),
		(xmlData_t) CFDataGetBytePtr(patternData), (mach_msg_type_number_t) CFDataGetLength(patternData), &status);
	CFRelease(keyData);
	CFRelease(patternData);
	return kr == KERN_SUCCESS ? status : -1000 - kr;
}

static int notifySetPatterns(mach_port_t session, CFStringRef key, CFStringRef first, CFStringRef second)
{
	const void *asked[2] = { first, second };
	CFArrayRef keys = CFArrayCreate(NULL, (const void **) &key, 1, &kCFTypeArrayCallBacks);
	CFArrayRef patterns = CFArrayCreate(NULL, asked, second ? 2 : 1, &kCFTypeArrayCallBacks);
	int status = notifySet(session, keys, patterns);
	CFRelease(keys);
	CFRelease(patterns);
	return status;
}

// how many keys a pattern matches, or -1 when it is refused
static long matches(SCDynamicStoreRef store, CFStringRef pattern)
{
	CFArrayRef keys = SCDynamicStoreCopyKeyList(store, pattern);
	long count = keys ? CFArrayGetCount(keys) : -1;
	if (keys)
		CFRelease(keys);
	return count;
}

// a pattern matches a whole key, anchored the way configd does it
static void checkWholeKeyPatterns(void)
{
	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-store-notify"), NULL, NULL);
	long all = matches(store, CFSTR(".*"));
	CHECK(all > 1);

	CHECK(matches(store, CFSTR("State:/Network/Interface")) == 1);
	CHECK(matches(store, CFSTR("^State:/Network/Interface")) == 1);
	CHECK(matches(store, CFSTR("State:/Network/Interface$")) == 1);
	CHECK(matches(store, CFSTR("^State:/Network/Interface$")) == 1);

	CHECK(matches(store, CFSTR("NoSuch|Network/Interface")) == 1);
	CHECK(matches(store, CFSTR("State:/Network/Int|NoSuch")) > 1);
	// one character outside ASCII breaks a pattern
	CHECK(matches(store, CFSTR(".*\u00e9|.*")) == -1 && SCError() == kSCStatusFailed);

	// a part of a key matches nothing
	CHECK(matches(store, CFSTR("Network/Interface")) == 0);
	CHECK(matches(store, CFSTR("State:/Network/Inter")) == 0);
	CHECK(matches(store, CFSTR("^State:/Network/Inter")) == 0);
	CHECK(matches(store, CFSTR("Network/Interface$")) == 0);
	CHECK(matches(store, CFSTR("State:/(Network/Inter|NoSuch)")) == 0);
	// a "$" that is escaped is a character of the key, not the end of it
	CHECK(matches(store, CFSTR("State:/Network/Interface\\$")) == 0);
	// only the ends of the whole text are anchored, so the "$" branch of "x|" ends every key
	CHECK(matches(store, CFSTR("NoSuch|")) == all);
	CFRelease(store);
}

// a pattern that is no regular expression is refused; one in a list ends the list
static void checkBrokenPatterns(mach_port_t session)
{
	CFStringRef key = CFSTR("State:/Network/Global/IPv4");
	CFStringRef other = CFSTR("State:/Network/Global/DNS");
	CFStringRef pattern = CFSTR("State:/Network/Interface/.*/IPv4");
	CFStringRef valid = CFSTR("State:/Network/Interface/.*/Link");
	CFStringRef broken = CFSTR("State:/(");

	CHECK(notifySetPatterns(session, key, pattern, NULL) == kSCStatusOK);

	CHECK(notifyAdd(session, broken, 1) == kSCStatusInvalidArgument);
	CHECK(notifyAdd(session, broken, 1) == kSCStatusInvalidArgument);
	CHECK(notifyRemove(session, broken, 1) == kSCStatusNoKey);
	// as a key, not a pattern, the same text is fine
	CHECK(notifyAdd(session, broken, 0) == kSCStatusOK);
	CHECK(notifyRemove(session, broken, 0) == kSCStatusOK);

	CHECK(notifySetPatterns(session, other, valid, broken) == kSCStatusInvalidArgument);
	CHECK(notifyAdd(session, other, 0) == kSCStatusKeyExists);
	CHECK(notifyAdd(session, valid, 1) == kSCStatusKeyExists);
	CHECK(notifyRemove(session, key, 0) == kSCStatusNoKey);
	CHECK(notifyRemove(session, pattern, 1) == kSCStatusNoKey);
	CHECK(notifyRemove(session, broken, 1) == kSCStatusNoKey);

	CHECK(notifySetPatterns(session, key, broken, valid) == kSCStatusInvalidArgument);
	CHECK(notifyAdd(session, key, 0) == kSCStatusKeyExists);
	CHECK(notifyRemove(session, other, 0) == kSCStatusNoKey);
	CHECK(notifyRemove(session, valid, 1) == kSCStatusNoKey);
	CHECK(notifySetPatterns(session, key, pattern, NULL) == kSCStatusOK);

	// an empty pattern is a valid one, as configd anchors it
	CHECK(notifyAdd(session, CFSTR(""), 1) == kSCStatusOK);
	CHECK(notifyRemove(session, CFSTR(""), 1) == kSCStatusOK);

	CFMutableStringRef longPattern = CFStringCreateMutable(NULL, 0);
	CFStringAppend(longPattern, CFSTR("State:/Network/("));
	for (int i = 0; i < 500; i++)
		CFStringAppend(longPattern, CFSTR("Global|"));
	CHECK(notifyAdd(session, longPattern, 1) == kSCStatusInvalidArgument);
	CFStringAppend(longPattern, CFSTR("Interface)/.*"));
	CHECK(notifyAdd(session, longPattern, 1) == kSCStatusOK);
	CHECK(notifyRemove(session, longPattern, 1) == kSCStatusOK);
	CFRelease(longPattern);

	// the public calls
	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-store-notify"), NULL, NULL);
	const void *mixed[2] = { valid, broken };
	CFArrayRef patterns = CFArrayCreate(NULL, mixed, 2, &kCFTypeArrayCallBacks);
	CHECK(!SCDynamicStoreSetNotificationKeys(store, NULL, patterns) && SCError() == kSCStatusInvalidArgument);
	CFRelease(patterns);
	patterns = CFArrayCreate(NULL, mixed, 1, &kCFTypeArrayCallBacks);
	CHECK(SCDynamicStoreSetNotificationKeys(store, NULL, patterns));
	CFRelease(patterns);
	CFArrayRef listed = SCDynamicStoreCopyKeyList(store, CFSTR(""));
	CHECK(listed != NULL && CFArrayGetCount(listed) == 0);
	if (listed)
		CFRelease(listed);
	CHECK(SCDynamicStoreCopyKeyList(store, broken) == NULL && SCError() == kSCStatusFailed);
	CFRelease(store);
}

// the number of changed keys the session reports, or -1 on an error
static int changedKeys(mach_port_t session, int *status)
{
	xmlDataOut_t list = NULL;
	mach_msg_type_number_t length = 0;
	*status = -1;
	if (notifychanges(session, &list, &length, status) != KERN_SUCCESS || *status != kSCStatusOK)
		return -1;
	CFDataRef bytes = CFDataCreate(NULL, (const UInt8 *) list, length);
	CFPropertyListRef keys = CFPropertyListCreateWithData(NULL, bytes, kCFPropertyListImmutable, NULL, NULL);
	CFRelease(bytes);
	vm_deallocate(mach_task_self(), (vm_address_t) list, length);
	int count = keys && CFGetTypeID(keys) == CFArrayGetTypeID() ? (int) CFArrayGetCount(keys) : -1;
	if (keys)
		CFRelease(keys);
	return count;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);

	mach_port_t server = MACH_PORT_NULL;
	if (bootstrap_look_up(bootstrap_port, "com.apple.SystemConfiguration.configd", &server) != KERN_SUCCESS) {
		printf("FAIL: the dynamic-store service is not available\n");
		return 1;
	}

	mach_port_t session = MACH_PORT_NULL;
	int status = -1;
	const char name[] = "sc-store-notify";
	CHECK(configopen(server, (xmlData_t) name, sizeof(name), NULL, 0, &session, &status) == KERN_SUCCESS && status == kSCStatusOK && session != MACH_PORT_NULL);

	CFStringRef key = CFSTR("State:/Network/Global/IPv4");
	CFStringRef pattern = CFSTR("State:/Network/Interface/.*/IPv4");
	CFArrayRef keys = CFArrayCreate(NULL, (const void **) &key, 1, &kCFTypeArrayCallBacks);
	CFArrayRef patterns = CFArrayCreate(NULL, (const void **) &pattern, 1, &kCFTypeArrayCallBacks);

	CHECK(notifySet(session, keys, patterns) == kSCStatusOK);
	CHECK(changedKeys(session, &status) == 0 && status == kSCStatusOK);

	// a watched key cannot be added twice, an unknown one cannot be removed
	CHECK(notifyAdd(session, key, 0) == kSCStatusKeyExists);
	CHECK(notifyAdd(session, CFSTR("State:/Network/Global/DNS"), 0) == kSCStatusOK);
	CHECK(notifyRemove(session, CFSTR("State:/Network/Global/DNS"), 0) == kSCStatusOK);
	CHECK(notifyRemove(session, CFSTR("State:/Network/Global/DNS"), 0) == kSCStatusNoKey);
	CHECK(notifyAdd(session, pattern, 1) == kSCStatusKeyExists);
	CHECK(notifyRemove(session, pattern, 1) == kSCStatusOK);

	// the watched lists are arrays of strings
	CFArrayRef numbers = CFArrayCreate(NULL, (const void *[]) { CFNumberCreate(NULL, kCFNumberIntType, &(int) { 1 }) }, 1, &kCFTypeArrayCallBacks);
	CHECK(notifySet(session, numbers, patterns) == kSCStatusInvalidArgument);
	CFRelease(numbers);

	checkBrokenPatterns(session);
	checkWholeKeyPatterns();

	// one notification port at a time, and its message id must be zero
	mach_port_t port = MACH_PORT_NULL;
	CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
	// the request moves a send right to the service each time
	CHECK(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
	CHECK(notifyviaport(session, port, 1, &status) == KERN_SUCCESS && status == kSCStatusInvalidArgument);
	CHECK(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
	CHECK(notifyviaport(session, port, 0, &status) == KERN_SUCCESS && status == kSCStatusOK);
	CHECK(mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS);
	CHECK(notifyviaport(session, port, 0, &status) == KERN_SUCCESS && status == kSCStatusNotifierActive);

	// nothing changes while we wait, so the port stays quiet
	struct { mach_msg_header_t header; mach_msg_trailer_t trailer; } message;
	kern_return_t kr = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(message), port, 2500, MACH_PORT_NULL);
	CHECK(kr == MACH_RCV_TIMED_OUT);

	CHECK(notifycancel(session, &status) == KERN_SUCCESS && status == kSCStatusOK);
	CFArrayRef empty = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
	CHECK(notifySet(session, empty, empty) == kSCStatusOK);
	CFRelease(empty);

	// a port of the service that is not a session
	CHECK(notifycancel(server, &status) == KERN_SUCCESS && status == kSCStatusNoStoreSession);
	CHECK(changedKeys(server, &status) == -1 && status == kSCStatusNoStoreSession);

	CFRelease(keys);
	CFRelease(patterns);
	printf(g_failures ? "FAILED\n" : "ok\n");
	return g_failures != 0;
}
