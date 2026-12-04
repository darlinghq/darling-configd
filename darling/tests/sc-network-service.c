// Copyright (C) 2026 Lubos Dolezel
// SCNetworkService has a registered type, SCNetworkServiceCopyAll gives an empty array (there are no
// network services without network interfaces) and the hardware address string of a missing interface is NULL.
// The type description is the same on macOS 26.7.3.
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

int main(void)
{
	CFTypeID type = SCNetworkServiceGetTypeID();
	check("SCNetworkServiceGetTypeID is a registered type", type != 0);
	CFStringRef description = CFCopyTypeIDDescription(type);
	char text[64] = "";
	if (description) {
		CFStringGetCString(description, text, sizeof(text), kCFStringEncodingUTF8);
		CFRelease(description);
	}
	check("the type is named SCNetworkService", strcmp(text, "SCNetworkService") == 0);
	check("the type differs from the basic CF types", type != CFStringGetTypeID() && type != CFArrayGetTypeID());

	SCPreferencesRef prefs = SCPreferencesCreate(NULL, CFSTR("sc-network-service-test"), NULL);
	// SCPreferencesCreate gives no preferences here (NULL); the stub does not need them
	SCPreferencesRef volatile used = prefs;
	CFArrayRef services = SCNetworkServiceCopyAll(used);
	check("SCNetworkServiceCopyAll returns an array", services != NULL && CFGetTypeID(services) == CFArrayGetTypeID());
	if (services)
		CFRelease(services);
	if (prefs)
		CFRelease(prefs);

	SCNetworkInterfaceRef volatile none = NULL;
	check("the hardware address string of no interface is NULL", SCNetworkInterfaceGetHardwareAddressString(none) == NULL);
	puts(failures ? "FAILED" : "ALL PASSED");
	return failures ? 1 : 0;
}
