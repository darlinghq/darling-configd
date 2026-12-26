// CFLAGS: -framework CoreFoundation -framework SystemConfiguration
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

static int type_name_is(CFTypeID type, const char *expected)
{
	CFStringRef desc = CFCopyTypeIDDescription(type);
	char buf[64] = "";
	if (desc != NULL) {
		CFStringGetCString(desc, buf, sizeof(buf), kCFStringEncodingUTF8);
		CFRelease(desc);
	}
	return strcmp(buf, expected) == 0;
}

static int all_strings(CFArrayRef arr)
{
	CFIndex count = CFArrayGetCount(arr);
	for (CFIndex i = 0; i < count; i++) {
		CFTypeRef item = CFArrayGetValueAtIndex(arr, i);
		if (item == NULL || CFGetTypeID(item) != CFStringGetTypeID())
			return 0;
	}
	return 1;
}

static void test_key_list(void)
{
	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-keylist-test"), NULL, NULL);
	check("SCDynamicStoreCreate succeeds", store != NULL);
	if (store == NULL)
		return;

	CFArrayRef badStore = SCDynamicStoreCopyKeyList((SCDynamicStoreRef)CFSTR("not-a-store"), CFSTR(".*"));
	check("CopyKeyList rejects invalid store", badStore == NULL && SCError() == kSCStatusNoStoreSession);
	if (badStore != NULL)
		CFRelease(badStore);

	CFStringRef volatile nullString = NULL;
	CFArrayRef nullPat = SCDynamicStoreCopyKeyList(store, nullString);
	check("CopyKeyList rejects NULL pattern", nullPat == NULL && SCError() == kSCStatusInvalidArgument);
	if (nullPat != NULL)
		CFRelease(nullPat);

	CFArrayRef nonStrPat = SCDynamicStoreCopyKeyList(store, (CFStringRef)kCFBooleanTrue);
	check("CopyKeyList rejects non-string pattern", nonStrPat == NULL && SCError() == kSCStatusInvalidArgument);
	if (nonStrPat != NULL)
		CFRelease(nonStrPat);

	CFArrayRef badRegex = SCDynamicStoreCopyKeyList(store, CFSTR("["));
	check("CopyKeyList rejects invalid regex", badRegex == NULL && SCError() == kSCStatusInvalidArgument);
	if (badRegex != NULL)
		CFRelease(badRegex);

	CFArrayRef allExplicit = SCDynamicStoreCopyKeyList(store, CFSTR(".*"));
	check("CopyKeyList explicit store '.*' returns string array",
		allExplicit != NULL && CFGetTypeID(allExplicit) == CFArrayGetTypeID() &&
		SCError() == kSCStatusOK && all_strings(allExplicit));
	if (allExplicit != NULL)
		CFRelease(allExplicit);

	CFArrayRef allDefault = SCDynamicStoreCopyKeyList(NULL, CFSTR(".*"));
	check("CopyKeyList NULL store '.*' returns string array",
		allDefault != NULL && CFGetTypeID(allDefault) == CFArrayGetTypeID() &&
		SCError() == kSCStatusOK && all_strings(allDefault));
	if (allDefault != NULL)
		CFRelease(allDefault);

	CFArrayRef none = SCDynamicStoreCopyKeyList(store, CFSTR("^NoSuchDomain:/Nonexistent/Key$"));
	check("CopyKeyList non-matching regex returns empty array",
		none != NULL && CFGetTypeID(none) == CFArrayGetTypeID() &&
		CFArrayGetCount(none) == 0 && SCError() == kSCStatusOK);
	if (none != NULL)
		CFRelease(none);

	CFStringRef ifaceKey = CFSTR("State:/Network/Interface");
	CFPropertyListRef ifaceVal = SCDynamicStoreCopyValue(store, ifaceKey);
	if (ifaceVal != NULL) {
		CFRelease(ifaceVal);
		CFArrayRef matchedExplicit = SCDynamicStoreCopyKeyList(store, CFSTR("^State:/Network/Interface$"));
		check("CopyKeyList explicit store matches State:/Network/Interface",
			matchedExplicit != NULL && CFArrayGetCount(matchedExplicit) == 1 &&
			CFEqual(CFArrayGetValueAtIndex(matchedExplicit, 0), ifaceKey) &&
			SCError() == kSCStatusOK);
		if (matchedExplicit != NULL)
			CFRelease(matchedExplicit);

		CFArrayRef matchedDefault = SCDynamicStoreCopyKeyList(NULL, CFSTR("^State:/Network/Interface$"));
		check("CopyKeyList NULL store matches State:/Network/Interface",
			matchedDefault != NULL && CFArrayGetCount(matchedDefault) == 1 &&
			CFEqual(CFArrayGetValueAtIndex(matchedDefault, 0), ifaceKey) &&
			SCError() == kSCStatusOK);
		if (matchedDefault != NULL)
			CFRelease(matchedDefault);
	}

	CFRelease(store);
}

static void test_network_interface(void)
{
	SCNetworkInterfaceRef volatile nullIface = NULL;
	check("GetInterface(NULL) returns NULL with invalid argument",
		SCNetworkInterfaceGetInterface(nullIface) == NULL && SCError() == kSCStatusInvalidArgument);
	check("GetInterface(wrong type) returns NULL with invalid argument",
		SCNetworkInterfaceGetInterface((SCNetworkInterfaceRef)CFSTR("bad")) == NULL &&
		SCError() == kSCStatusInvalidArgument);

	CFArrayRef interfaces = SCNetworkInterfaceCopyAll();
	check("SCNetworkInterfaceCopyAll returns array", interfaces != NULL);
	if (interfaces != NULL) {
		CFIndex count = CFArrayGetCount(interfaces);
		int allLeaf = 1;
		for (CFIndex i = 0; i < count; i++) {
			SCNetworkInterfaceRef iface = (SCNetworkInterfaceRef)CFArrayGetValueAtIndex(interfaces, i);
			if (SCNetworkInterfaceGetInterface(iface) != NULL)
				allLeaf = 0;
		}
		check("GetInterface returns NULL for all leaf interfaces", allLeaf);
		CFRelease(interfaces);
	}
}

static void test_prefs_and_network_set(void)
{
	CFTypeID prefsType = SCPreferencesGetTypeID();
	check("SCPreferencesGetTypeID is registered", prefsType != 0 && type_name_is(prefsType, "SCPreferences"));

	CFStringRef volatile nullNameStr = NULL;
	SCPreferencesRef nullName = SCPreferencesCreate(NULL, nullNameStr, NULL);
	check("SCPreferencesCreate rejects NULL name", nullName == NULL && SCError() == kSCStatusInvalidArgument);
	if (nullName != NULL)
		CFRelease(nullName);

	SCPreferencesRef badName = SCPreferencesCreate(NULL, (CFStringRef)kCFBooleanTrue, NULL);
	check("SCPreferencesCreate rejects non-string name", badName == NULL && SCError() == kSCStatusInvalidArgument);
	if (badName != NULL)
		CFRelease(badName);

	SCPreferencesRef badID = SCPreferencesCreate(NULL, CFSTR("sc-test"), (CFStringRef)kCFBooleanTrue);
	check("SCPreferencesCreate rejects non-string prefsID", badID == NULL && SCError() == kSCStatusInvalidArgument);
	if (badID != NULL)
		CFRelease(badID);

	SCPreferencesRef prefs = SCPreferencesCreate(NULL, CFSTR("sc-test"), NULL);
	check("SCPreferencesCreate succeeds",
		prefs != NULL && CFGetTypeID(prefs) == prefsType && SCError() == kSCStatusOK);
	if (prefs != NULL) {
		CFArrayRef services = SCNetworkServiceCopyAll(prefs);
		check("SCNetworkServiceCopyAll returns empty array for prefs",
			services != NULL && CFGetTypeID(services) == CFArrayGetTypeID() &&
			CFArrayGetCount(services) == 0);
		if (services != NULL)
			CFRelease(services);
		check("SCNetworkServiceCopy returns NULL for unknown service",
			SCNetworkServiceCopy(prefs, CFSTR("00000000-0000-0000-0000-000000000000")) == NULL);
		CFRelease(prefs);
	}

	SCPreferencesRef authPrefsDefault = SCPreferencesCreateWithAuthorization(NULL, CFSTR("sc-test"), NULL, NULL);
	check("SCPreferencesCreateWithAuthorization default prefsID succeeds",
		authPrefsDefault != NULL && CFGetTypeID(authPrefsDefault) == prefsType && SCError() == kSCStatusOK);

	SCPreferencesRef authPrefsNamed = SCPreferencesCreateWithAuthorization(
		NULL, CFSTR("sc-test"), CFSTR("preferences.plist"), NULL);
	check("SCPreferencesCreateWithAuthorization named prefsID succeeds",
		authPrefsNamed != NULL && CFGetTypeID(authPrefsNamed) == prefsType && SCError() == kSCStatusOK);

	CFTypeID setType = SCNetworkSetGetTypeID();
	check("SCNetworkSetGetTypeID is registered", setType != 0 && type_name_is(setType, "SCNetworkSet"));

	SCPreferencesRef volatile nullPrefs = NULL;
	check("SCNetworkSetCopyCurrent(NULL) returns NULL with no prefs session",
		SCNetworkSetCopyCurrent(nullPrefs) == NULL && SCError() == kSCStatusNoPrefsSession);
	check("SCNetworkSetCopyCurrent(wrong type) returns NULL with invalid argument",
		SCNetworkSetCopyCurrent((SCPreferencesRef)CFSTR("bad")) == NULL &&
		SCError() == kSCStatusInvalidArgument);

	SCNetworkSetRef volatile nullSet = NULL;
	check("SCNetworkSetCopyServices(NULL) returns NULL with invalid argument",
		SCNetworkSetCopyServices(nullSet) == NULL && SCError() == kSCStatusInvalidArgument);
	check("SCNetworkSetCopyServices(wrong type) returns NULL with invalid argument",
		SCNetworkSetCopyServices((SCNetworkSetRef)CFSTR("bad")) == NULL &&
		SCError() == kSCStatusInvalidArgument);

	if (authPrefsDefault != NULL) {
		SCNetworkSetRef set1 = SCNetworkSetCopyCurrent(authPrefsDefault);
		check("SCNetworkSetCopyCurrent returns SCNetworkSet",
			set1 != NULL && CFGetTypeID(set1) == setType && SCError() == kSCStatusOK);

		SCNetworkSetRef set2 = SCNetworkSetCopyCurrent(authPrefsDefault);
		check("SCNetworkSetCopyCurrent returns equal set with equal hash",
			set1 != NULL && set2 != NULL && CFEqual(set1, set2) && CFHash(set1) == CFHash(set2));
		if (set2 != NULL)
			CFRelease(set2);

		if (authPrefsNamed != NULL) {
			SCNetworkSetRef namedSet = SCNetworkSetCopyCurrent(authPrefsNamed);
			check("SCNetworkSetCopyCurrent sets from different prefs are not equal",
				set1 != NULL && namedSet != NULL && !CFEqual(set1, namedSet));
			if (namedSet != NULL)
				CFRelease(namedSet);
		}

		/* Release prefs before set1 to verify the set retains its prefs. */
		CFRelease(authPrefsDefault);
		authPrefsDefault = NULL;

		if (set1 != NULL) {
			/* Trigger a prior error to confirm CopyServices clears it on success. */
			(void)SCNetworkSetCopyServices(nullSet);
			CFArrayRef services = SCNetworkSetCopyServices(set1);
			check("SCNetworkSetCopyServices returns array and clears prior error after prefs release",
				services != NULL && CFGetTypeID(services) == CFArrayGetTypeID() &&
				SCError() == kSCStatusOK);
			if (services != NULL)
				CFRelease(services);
			CFRelease(set1);
		}
	}

	if (authPrefsNamed != NULL)
		CFRelease(authPrefsNamed);
}

int main(void)
{
	test_key_list();
	test_network_interface();
	test_prefs_and_network_set();
	printf("%s\n", failures ? "FAILED" : "ALL PASSED");
	return failures != 0;
}
