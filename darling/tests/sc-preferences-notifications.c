// CFLAGS: -framework CoreFoundation -framework SystemConfiguration
// The callback and the queue of a preferences session. The test also passes on macOS.
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

static int failures;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

static int retained;
static atomic_int released;
static int infos[2];

static const void *retain_info(const void *info)
{
	retained++;
	return (const int *)info + 1;
}

static void release_info(const void *info)
{
	if (info == &infos[1])
		released++;
}

static void changed(SCPreferencesRef prefs, SCPreferencesNotification type, void *info)
{
	(void)prefs;
	(void)type;
	(void)info;
}

int main(void)
{
	dispatch_queue_t queue = dispatch_queue_create("sc-preferences", NULL);
	SCPreferencesContext context = { 0, &infos[0], retain_info, release_info, NULL };
	SCPreferencesRef prefs = SCPreferencesCreate(NULL, CFSTR("sc-preferences-test"), NULL);

	check("session", prefs != NULL);
	if (prefs == NULL)
		return 1;

	check("queue without a callback", SCPreferencesSetDispatchQueue(prefs, queue));
	check("no second queue", !SCPreferencesSetDispatchQueue(prefs, queue) && SCError() == kSCStatusInvalidArgument);
	check("queue removed", SCPreferencesSetDispatchQueue(prefs, NULL));
	check("no queue to remove", !SCPreferencesSetDispatchQueue(prefs, NULL) && SCError() == kSCStatusInvalidArgument);

	check("callback", SCPreferencesSetCallback(prefs, changed, &context) && retained == 1 && released == 0);
	check("callback replaced", SCPreferencesSetCallback(prefs, changed, &context) && retained == 2 && released == 1);
	check("callback removed", SCPreferencesSetCallback(prefs, NULL, NULL) && retained == 2 && released == 2);
	check("callback without a context", SCPreferencesSetCallback(prefs, changed, NULL));
	check("queue again", SCPreferencesSetDispatchQueue(prefs, queue) && SCPreferencesSetDispatchQueue(prefs, NULL));

	SCPreferencesSynchronize(prefs);
	check("session after synchronizing", CFGetTypeID(prefs) == SCPreferencesGetTypeID());

	check("callback of no session", !SCPreferencesSetCallback(NULL, changed, NULL) && SCError() == kSCStatusNoPrefsSession);
	check("queue of no session", !SCPreferencesSetDispatchQueue(NULL, queue) && SCError() == kSCStatusNoPrefsSession);

	check("last callback", SCPreferencesSetCallback(prefs, changed, &context) && retained == 3 && released == 2);
	check("last queue", SCPreferencesSetDispatchQueue(prefs, queue));
	CFRelease(prefs);
	check("a queue keeps the session", released == 2);
	check("last queue removed", SCPreferencesSetDispatchQueue(prefs, NULL));
	// macOS frees the session a little later, on another thread.
	for (int i = 0; i < 500 && released == 2; i++)
		usleep(10000);
	check("session freed", released == 3);
	dispatch_release(queue);
	printf("%s\n", failures ? "FAILED" : "ALL PASS");
	return failures != 0;
}
