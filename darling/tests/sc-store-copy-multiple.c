// Copyright (C) 2026 Lubos Dolezel
//
// configget_m of the dynamic-store service (com.apple.SystemConfiguration.configd), the routine under
// SCDynamicStoreCopyMultiple, spoken to directly with the MIG stubs of config.defs: the reply is a dictionary
// whose values are each a serialized property list, the form the framework unserializes value by value.
// The network state it returns has the shape configd publishes. Passes on macOS 26.7.3.
//
// Build with the MIG user stubs of the framework, e.g.
//   cc -I<build>/src/external/configd/SystemConfiguration.fproj -I<src>/external/configd/SystemConfiguration.fproj \
//      sc-store-copy-multiple.c -framework CoreFoundation -framework SystemConfiguration
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "configUser.c"

static int failures;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

static CFDataRef serialize(CFPropertyListRef list)
{
	return CFPropertyListCreateData(NULL, list, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
}

static CFPropertyListRef unserialize(const void *bytes, CFIndex length)
{
	CFDataRef data = CFDataCreate(NULL, bytes, length);
	CFPropertyListRef list = CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL);
	CFRelease(data);
	return list;
}

// configget_m with keys and patterns; returns the reply dictionary or NULL, and the status.
static CFDictionaryRef copyMultiple(mach_port_t session, CFArrayRef keys, CFArrayRef patterns, int *status)
{
	CFDataRef keyData = serialize(keys), patternData = serialize(patterns);
	xmlDataOut_t reply = NULL;
	mach_msg_type_number_t length = 0;
	*status = -1;
	kern_return_t kr = configget_m(session, (xmlData_t) CFDataGetBytePtr(keyData), (mach_msg_type_number_t) CFDataGetLength(keyData),
		(xmlData_t) CFDataGetBytePtr(patternData), (mach_msg_type_number_t) CFDataGetLength(patternData), &reply, &length, status);
	CFRelease(keyData);
	CFRelease(patternData);
	if (kr != KERN_SUCCESS || *status != kSCStatusOK)
		return NULL;
	CFPropertyListRef list = unserialize(reply, length);
	vm_deallocate(mach_task_self(), (vm_address_t) reply, length);
	if (list && CFGetTypeID(list) != CFDictionaryGetTypeID()) {
		CFRelease(list);
		list = NULL;
	}
	return list;
}

struct valueCheck {
	int count;
	int data;
	int dictionaries;
};

static void checkValue(const void *key, const void *value, void *context)
{
	struct valueCheck *values = context;
	values->count++;
	if (CFGetTypeID(value) != CFDataGetTypeID())
		return;
	values->data++;
	CFPropertyListRef list = unserialize(CFDataGetBytePtr(value), CFDataGetLength(value));
	if (list && CFGetTypeID(list) == CFDictionaryGetTypeID())
		values->dictionaries++;
	if (list)
		CFRelease(list);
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
	const char name[] = "sc-store-copy-multiple";
	check("a session opens", configopen(server, (xmlData_t) name, sizeof(name), NULL, 0, &session, &status) == KERN_SUCCESS &&
		status == kSCStatusOK && session != MACH_PORT_NULL);

	CFStringRef key = CFSTR("State:/Network/Global/IPv4");
	CFStringRef patternList[] = { CFSTR("State:/Network/Interface/.*/Link"), CFSTR("State:/Network/Service/.*/IPv4"),
		CFSTR("Setup:/Network/Global/.*") };
	CFArrayRef keys = CFArrayCreate(NULL, (const void **) &key, 1, &kCFTypeArrayCallBacks);
	CFArrayRef patterns = CFArrayCreate(NULL, (const void **) patternList, 3, &kCFTypeArrayCallBacks);
	CFDictionaryRef reply = copyMultiple(session, keys, patterns, &status);
	check("configget_m succeeds", reply != NULL && status == kSCStatusOK);
	if (reply) {
		struct valueCheck values = { 0 };
		CFDictionaryApplyFunction(reply, checkValue, &values);
		check("the reply has the global IPv4 state", CFDictionaryContainsKey(reply, key));
		check("every value is data", values.count > 0 && values.data == values.count);
		check("every value is a serialized dictionary", values.dictionaries == values.count);
		CFRelease(reply);
	}

	// a key that does not exist is left out
	CFStringRef missing = CFSTR("State:/Network/Missing/Key");
	CFArrayRef missingKeys = CFArrayCreate(NULL, (const void **) &missing, 1, &kCFTypeArrayCallBacks);
	CFArrayRef none = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
	reply = copyMultiple(session, missingKeys, none, &status);
	check("a missing key gives an empty dictionary", reply != NULL && CFDictionaryGetCount(reply) == 0);
	if (reply)
		CFRelease(reply);

	// a pattern that is no string or no regular expression is left out, the others still match
	int one = 1;
	const void *mixedList[] = { CFSTR("("), CFNumberCreate(NULL, kCFNumberIntType, &one), CFSTR("State:/Network/Global/IPv4") };
	CFArrayRef mixed = CFArrayCreate(NULL, mixedList, 3, &kCFTypeArrayCallBacks);
	reply = copyMultiple(session, mixed, mixed, &status);
	check("bad patterns and non-strings are left out", reply != NULL && status == kSCStatusOK && CFDictionaryContainsKey(reply, key));
	if (reply)
		CFRelease(reply);

	printf("%s\n", failures ? "FAILED" : "ALL PASSED");
	return failures != 0;
}
