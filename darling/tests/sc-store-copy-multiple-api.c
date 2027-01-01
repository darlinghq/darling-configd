// SCDynamicStoreCopyMultiple: the keys asked for and the keys the patterns match,
// with the values SCDynamicStoreCopyValue gives, and the error domain of the framework.
//
//   cc sc-store-copy-multiple-api.c -framework CoreFoundation -framework SystemConfiguration
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <stdio.h>

static int failures;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

int main(void)
{
	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-store-copy-multiple-api"), NULL, NULL);
	CFArrayRef all = SCDynamicStoreCopyKeyList(store, CFSTR(".*"));
	check("the store lists keys", all != NULL && CFArrayGetCount(all) > 0);
	if (failures)
		return 1;

	const void *pattern = CFSTR(".*");
	CFArrayRef patterns = CFArrayCreate(NULL, &pattern, 1, &kCFTypeArrayCallBacks);
	CFDictionaryRef matched = SCDynamicStoreCopyMultiple(store, NULL, patterns);
	// The network may change between two calls: only a key listed before and after must be there.
	CFArrayRef later = SCDynamicStoreCopyKeyList(store, CFSTR(".*"));
	int complete = matched != NULL && later != NULL;
	for (CFIndex i = 0; complete && i < CFArrayGetCount(all); i++) {
		CFStringRef listed = CFArrayGetValueAtIndex(all, i);
		if (CFArrayContainsValue(later, CFRangeMake(0, CFArrayGetCount(later)), listed))
			complete = CFDictionaryContainsKey(matched, listed);
	}
	check("a pattern gives every key it matches", complete);

	CFStringRef key = CFArrayGetValueAtIndex(all, 0);
	const void *asked[2] = { key, CFSTR("State:/no/such/key") };
	CFArrayRef keys = CFArrayCreate(NULL, asked, 2, &kCFTypeArrayCallBacks);
	CFPropertyListRef before = SCDynamicStoreCopyValue(store, key);
	CFDictionaryRef named = SCDynamicStoreCopyMultiple(store, keys, NULL);
	CFPropertyListRef after = SCDynamicStoreCopyValue(store, key);
	check("a named key gives its value and a missing key nothing",
		named != NULL && before != NULL && after != NULL && CFDictionaryGetCount(named) == 1
		&& CFDictionaryContainsKey(named, key)
		&& (!CFEqual(before, after) || CFEqual(CFDictionaryGetValue(named, key), before)));

	CFDictionaryRef nothing = SCDynamicStoreCopyMultiple(store, NULL, NULL);
	check("nothing asked for gives an empty dictionary", nothing != NULL && CFDictionaryGetCount(nothing) == 0);

	int one = 1;
	const void *mixedList[] = { CFSTR("("), CFNumberCreate(NULL, kCFNumberIntType, &one), key };
	CFArrayRef mixed = CFArrayCreate(NULL, mixedList, 3, &kCFTypeArrayCallBacks);
	CFDictionaryRef kept = SCDynamicStoreCopyMultiple(store, NULL, mixed);
	check("a broken pattern and a non-string are left out", kept != NULL && CFDictionaryContainsKey(kept, key));

	check("keys that are no array are an invalid argument",
		SCDynamicStoreCopyMultiple(store, (CFArrayRef) key, NULL) == NULL && SCError() == kSCStatusInvalidArgument);

	check("the error domain is a string", kCFErrorDomainSystemConfiguration != NULL
		&& CFStringGetLength(kCFErrorDomainSystemConfiguration) > 0);

	printf(failures ? "FAILED\n" : "PASS all\n");
	return failures ? 1 : 0;
}
