// CFLAGS: -framework CoreFoundation -framework SystemConfiguration
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

static int failures;
static atomic_int calls, on_main, references;
static atomic_uint last;

static void check(const char *name, int ok)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok)
		failures++;
}

static const void *hold(const void *info) { references++; return info; }
static void drop(const void *info) { references--; }

static void changed(SCNetworkReachabilityRef target, SCNetworkReachabilityFlags flags, void *info)
{
	last = info == &calls ? flags : 0xbad;
	on_main = pthread_main_np();
	calls++;
}

static void watch(SCNetworkReachabilityRef target)
{
	SCNetworkReachabilityContext context = { 0, &calls, hold, drop, NULL };
	calls = 0;
	last = 0xbad;
	SCNetworkReachabilitySetCallback(target, changed, &context);
}

static int calls_after(double seconds)
{
	CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + seconds;
	while (CFAbsoluteTimeGetCurrent() < end)
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	return calls;
}

/* A lookup takes long when a name server does not answer. After one that was never reported, the others wait less. */
static int reported(int count)
{
	static int limit = 40;
	for (int i = 0; i < limit && calls < count; i++)
		calls_after(1);
	if (calls < count)
		limit = 2;
	return calls_after(1) == count;
}

static SCNetworkReachabilityRef named(const char *name) { return SCNetworkReachabilityCreateWithName(NULL, name); }

struct step { SCNetworkReachabilityRef target; dispatch_queue_t queue; int ok; };

static void on_and_off(void *info)
{
	struct step *s = info;
	s->ok = SCNetworkReachabilitySetDispatchQueue(s->target, s->queue);
	usleep(500000);
	s->ok = SCNetworkReachabilitySetDispatchQueue(s->target, NULL) && s->ok;
}

int main(void)
{
	const SCNetworkReachabilityFlags local = kSCNetworkReachabilityFlagsReachable | kSCNetworkReachabilityFlagsIsLocalAddress | kSCNetworkReachabilityFlagsIsDirect;
	dispatch_queue_t queue = dispatch_queue_create("reachability", NULL);
	CFRunLoopRef loop = CFRunLoopGetMain();
	CFStringRef mode = kCFRunLoopDefaultMode;
	SCNetworkReachabilityFlags flags;
	setvbuf(stdout, NULL, _IONBF, 0);

	SCNetworkReachabilityRef t = named("localhost");
	watch(t);
	check("a queue is accepted", SCNetworkReachabilitySetDispatchQueue(t, queue));
	check("a name is reported once on a queue", reported(1));
	check("not on the main thread", !on_main);
	check("localhost is a local address", last == local);
	check("a second queue is refused", !SCNetworkReachabilitySetDispatchQueue(t, queue) && SCError() == kSCStatusInvalidArgument);
	check("a run loop as well is refused", !SCNetworkReachabilityScheduleWithRunLoop(t, loop, mode));
	check("a run loop that is not used is refused", !SCNetworkReachabilityUnscheduleFromRunLoop(t, loop, mode));
	check("the queue is removed", SCNetworkReachabilitySetDispatchQueue(t, NULL));
	check("but only once", !SCNetworkReachabilitySetDispatchQueue(t, NULL) && SCError() == kSCStatusInvalidArgument);
	watch(t);
	check("a run loop is accepted", SCNetworkReachabilityScheduleWithRunLoop(t, loop, mode));
	check("a queue as well is refused", !SCNetworkReachabilitySetDispatchQueue(t, queue));
	check("another mode is accepted", SCNetworkReachabilityScheduleWithRunLoop(t, loop, CFSTR("other")));
	check("a name is reported once on a run loop", reported(1) && last == local);
	check("on its thread", on_main);
	check("the modes are removed", SCNetworkReachabilityUnscheduleFromRunLoop(t, loop, mode) && SCNetworkReachabilityUnscheduleFromRunLoop(t, loop, CFSTR("other")));
	check("but not twice", !SCNetworkReachabilityUnscheduleFromRunLoop(t, loop, mode));

	watch(t);
	SCNetworkReachabilitySetDispatchQueue(t, queue);
	SCNetworkReachabilityGetFlags(t, &flags);
	check("a name that is found is reported after a question too", reported(1));
	SCNetworkReachabilitySetDispatchQueue(t, NULL);

	struct step s = { t, queue, 0 };
	watch(t);
	dispatch_sync_f(queue, &s, on_and_off);
	check("nothing is reported once the queue is removed", s.ok && calls_after(2) == 0);

	SCNetworkReachabilitySetCallback(t, NULL, NULL);
	check("the context is released", references == 0);
	watch(t);
	SCNetworkReachabilitySetDispatchQueue(t, queue);
	reported(1);
	watch(t);
	check("a new callback is not called for an old result", calls_after(1) == 0);
	SCNetworkReachabilitySetDispatchQueue(t, NULL);
	CFRelease(t);
	calls_after(1); /* macOS lets go of it on the queue */
	check("the context is released with the target", references == 0);

	t = named("localhost");
	watch(t);
	SCNetworkReachabilitySetDispatchQueue(t, queue);
	CFRelease(t);
	check("a target lives while it is scheduled", reported(1) && references == 1);

	SCNetworkReachabilityRef two[] = { named("localhost"), named("localhost") };
	watch(two[0]);
	SCNetworkReachabilityContext context = { 0, &calls, hold, drop, NULL };
	SCNetworkReachabilitySetCallback(two[1], changed, &context);
	for (int i = 0; i < 2; i++)
		SCNetworkReachabilitySetDispatchQueue(two[i], queue);
	check("two targets are both reported", reported(2) && last == local);
	for (int i = 0; i < 2; i++) {
		SCNetworkReachabilitySetDispatchQueue(two[i], NULL);
		CFRelease(two[i]);
	}

	t = named("no-such-host.invalid");
	watch(t);
	SCNetworkReachabilitySetDispatchQueue(t, queue);
	check("a name that does not exist is not reachable", reported(1) && last == 0);
	SCNetworkReachabilitySetDispatchQueue(t, NULL);
	CFRelease(t);

	struct sockaddr_in address = { .sin_len = sizeof(address), .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	t = SCNetworkReachabilityCreateWithAddress(NULL, (struct sockaddr *)&address);
	watch(t);
	check("an address can be scheduled", SCNetworkReachabilitySetDispatchQueue(t, queue));
	check("an address is not reported", calls_after(2) == 0);
	SCNetworkReachabilitySetDispatchQueue(t, NULL);
	CFRelease(t);
	t = named("127.0.0.1");
	watch(t);
	SCNetworkReachabilityScheduleWithRunLoop(t, loop, mode);
	check("nor is one that was given as a name", calls_after(2) == 0);
	SCNetworkReachabilityUnscheduleFromRunLoop(t, loop, mode);
	CFRelease(t);

	printf("%d failures\n", failures);
	return failures != 0;
}
