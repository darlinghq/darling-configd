// Copyright (C) 2026 Lubos Dolezel
// The dynamic store describes the network the way configd publishes it: the primary service of
// State:/Network/Global/IPv4 is first in the service order, has the primary interface in its IPv4
// state and setup, and the interface is listed with an active link. See sc-network-state.md.
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <stdarg.h>
#include <stdio.h>

static int failures;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

static CFDictionaryRef copyDictionary(SCDynamicStoreRef store, CFStringRef format, ...)
{
	va_list arguments;
	va_start(arguments, format);
	CFStringRef key = CFStringCreateWithFormatAndArguments(NULL, NULL, format, arguments);
	va_end(arguments);
	CFPropertyListRef value = SCDynamicStoreCopyValue(store, key);
	CFRelease(key);
	if (value && CFGetTypeID(value) != CFDictionaryGetTypeID()) {
		CFRelease(value);
		value = NULL;
	}
	return value;
}

static int arrayContains(CFDictionaryRef dictionary, CFStringRef property, CFTypeRef value)
{
	CFArrayRef array = dictionary ? CFDictionaryGetValue(dictionary, property) : NULL;
	return array && CFGetTypeID(array) == CFArrayGetTypeID() &&
		CFArrayContainsValue(array, CFRangeMake(0, CFArrayGetCount(array)), value);
}

static int nonEmptyArray(CFDictionaryRef dictionary, CFStringRef property)
{
	CFArrayRef array = dictionary ? CFDictionaryGetValue(dictionary, property) : NULL;
	return array && CFGetTypeID(array) == CFArrayGetTypeID() && CFArrayGetCount(array) > 0;
}

static int equalValue(CFDictionaryRef dictionary, CFStringRef property, CFTypeRef value)
{
	CFTypeRef other = dictionary ? CFDictionaryGetValue(dictionary, property) : NULL;
	return other && value && CFEqual(other, value);
}

int main(void)
{
	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-network-state"), NULL, NULL);
	check("a dynamic store session opens", store != NULL);
	CFDictionaryRef global = copyDictionary(store, CFSTR("State:/Network/Global/IPv4"));
	if (!global) {
		printf("SKIP: the host has no IPv4 route\n");
		return 0;
	}
	CFStringRef interface = CFDictionaryGetValue(global, CFSTR("PrimaryInterface"));
	CFStringRef service = CFDictionaryGetValue(global, CFSTR("PrimaryService"));
	CFStringRef router = CFDictionaryGetValue(global, CFSTR("Router"));
	check("the global IPv4 state names the primary interface", interface && CFGetTypeID(interface) == CFStringGetTypeID());
	check("the global IPv4 state names the primary service", service && CFGetTypeID(service) == CFStringGetTypeID());
	if (!interface || !service)
		return 1;

	CFDictionaryRef order = copyDictionary(store, CFSTR("Setup:/Network/Global/IPv4"));
	check("the primary service is in the service order", arrayContains(order, CFSTR("ServiceOrder"), service));

	CFDictionaryRef setup = copyDictionary(store, CFSTR("Setup:/Network/Service/%@/Interface"), service);
	check("the setup of the primary service names the primary interface", equalValue(setup, CFSTR("DeviceName"), interface));

	CFDictionaryRef state = copyDictionary(store, CFSTR("State:/Network/Service/%@/IPv4"), service);
	check("the IPv4 state of the primary service names the primary interface", equalValue(state, CFSTR("InterfaceName"), interface));
	check("the IPv4 state of the primary service has addresses", nonEmptyArray(state, CFSTR("Addresses")));
	check("the IPv4 state of the primary service has subnet masks", nonEmptyArray(state, CFSTR("SubnetMasks")));
	if (router)
		check("the service has the router of the global state", equalValue(state, CFSTR("Router"), router));

	CFDictionaryRef interfaces = copyDictionary(store, CFSTR("State:/Network/Interface"));
	check("the primary interface is in the interface list", arrayContains(interfaces, CFSTR("Interfaces"), interface));
	CFDictionaryRef link = copyDictionary(store, CFSTR("State:/Network/Interface/%@/Link"), interface);
	check("the link of the primary interface is active", equalValue(link, CFSTR("Active"), kCFBooleanTrue));
	CFDictionaryRef addresses = copyDictionary(store, CFSTR("State:/Network/Interface/%@/IPv4"), interface);
	CFArrayRef serviceAddresses = state ? CFDictionaryGetValue(state, CFSTR("Addresses")) : NULL;
	check("the interface has the address of the service", serviceAddresses && CFArrayGetCount(serviceAddresses) &&
		arrayContains(addresses, CFSTR("Addresses"), CFArrayGetValueAtIndex(serviceAddresses, 0)));

	CFRelease(global);
	printf("%s\n", failures ? "FAILED" : "ALL PASSED");
	return failures != 0;
}
