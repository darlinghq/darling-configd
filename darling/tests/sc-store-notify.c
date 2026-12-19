// Copyright (C) 2026 Lubos Dolezel
//
// The notification calls of an SCDynamicStore session that reads the host's network state: the watched keys and
// patterns can be set (and replaced, and cleared), the list of changed keys is a (here empty) array, and a run loop
// source installs the notifier and does not call back while nothing changes. Documented in SCDynamicStore.h.
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <stdio.h>

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s (status %d)\n", __LINE__, #cond, SCError()); g_failures++; } } while (0)

static int g_callbacks = 0;

static void changed(SCDynamicStoreRef store, CFArrayRef keys, void *info)
{
	(void) store; (void) keys; (void) info;
	++g_callbacks;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);

	SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("sc-store-notify"), changed, NULL);
	CHECK(store != NULL);
	if (!store)
		return 1;

	CFStringRef key = CFSTR("State:/Network/Global/IPv4");
	CFStringRef patternValue = CFSTR("State:/Network/Interface/.*/IPv4");
	CFArrayRef keys = CFArrayCreate(NULL, (const void **) &key, 1, &kCFTypeArrayCallBacks);
	CFArrayRef patterns = CFArrayCreate(NULL, (const void **) &patternValue, 1, &kCFTypeArrayCallBacks);

	CHECK(SCDynamicStoreSetNotificationKeys(store, keys, patterns));

	CFArrayRef notified = SCDynamicStoreCopyNotifiedKeys(store);
	CHECK(notified != NULL && CFArrayGetCount(notified) == 0);
	if (notified)
		CFRelease(notified);

	// the watched keys are replaced as a whole
	CFArrayRef both = CFArrayCreate(NULL, (const void *[]) { key, CFSTR("State:/Network/Global/DNS") }, 2, &kCFTypeArrayCallBacks);
	CHECK(SCDynamicStoreSetNotificationKeys(store, both, NULL));
	CHECK(SCDynamicStoreSetNotificationKeys(store, keys, patterns));
	CFRelease(both);

	// the run loop source installs the notifier; with nothing changing it never calls back
	CFRunLoopSourceRef source = SCDynamicStoreCreateRunLoopSource(NULL, store, 0);
	CHECK(source != NULL);
	if (source) {
		CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 2.5, false);
		CHECK(g_callbacks == 0);
		CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
		CFRelease(source);
	}
	CHECK(SCDynamicStoreSetNotificationKeys(store, NULL, NULL));

	CFRelease(keys);
	CFRelease(patterns);
	CFRelease(store);
	printf(g_failures ? "FAILED\n" : "ok\n");
	return g_failures != 0;
}
