#include "../configd/read-store.h"
#include <SystemConfiguration/SystemConfiguration.h>
#include <SystemConfiguration/SCDynamicStoreCopySpecificPrivate.h>
#include <SystemConfiguration/SCNetworkConfiguration.h>
#include <SystemConfiguration/SCNetworkConnection.h>
#include <CoreFoundation/CFRuntime.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <mach/mach_error.h>
#include <servers/bootstrap.h>
#include "SCErrorMessages.h"

__attribute__((visibility("hidden"))) void setSCError(int status);

#ifdef DEBUG
#define STUB() printf("STUB %s\n", __func__)
#else
#define STUB() do {} while (0)
#endif

const CFStringRef kSCDynamicStoreUseSessionKeys = CFSTR("UseSessionKeys");
// The value configd's SCD.c gives it.
const CFStringRef kCFErrorDomainSystemConfiguration = CFSTR("com.apple.SystemConfiguration");

const CFStringRef kSCNetworkInterfaceType6to4      = CFSTR("6to4");
const CFStringRef kSCNetworkInterfaceTypeBluetooth  = CFSTR("Bluetooth");
const CFStringRef kSCNetworkInterfaceTypeBond       = CFSTR("Bond");
const CFStringRef kSCNetworkInterfaceTypeBridge     = CFSTR("Bridge");
const CFStringRef kSCNetworkInterfaceTypeEthernet   = CFSTR("Ethernet");
const CFStringRef kSCNetworkInterfaceTypeFireWire   = CFSTR("FireWire");
const CFStringRef kSCNetworkInterfaceTypeIEEE80211  = CFSTR("IEEE80211");
const CFStringRef kSCNetworkInterfaceTypeIPSec      = CFSTR("IPSec");
const CFStringRef kSCNetworkInterfaceTypeIrDA       = CFSTR("IrDA");
const CFStringRef kSCNetworkInterfaceTypeL2TP       = CFSTR("L2TP");
const CFStringRef kSCNetworkInterfaceTypeLoopback   = CFSTR("Loopback");
const CFStringRef kSCNetworkInterfaceTypeModem      = CFSTR("Modem");
const CFStringRef kSCNetworkInterfaceTypePPP        = CFSTR("PPP");
const CFStringRef kSCNetworkInterfaceTypePPTP       = CFSTR("PPTP");
const CFStringRef kSCNetworkInterfaceTypeSerial     = CFSTR("Serial");
const CFStringRef kSCNetworkInterfaceTypeVLAN       = CFSTR("VLAN");
const CFStringRef kSCNetworkInterfaceTypeVPN        = CFSTR("VPN");
const CFStringRef kSCNetworkInterfaceTypeWWAN       = CFSTR("WWAN");
const CFStringRef kSCNetworkInterfaceTypeIPv4       = CFSTR("IPv4");

// Darling has no network services, as it has no network interfaces
// (SCNetworkInterfaceCopyAll lists none): the list is empty, and no service object is
// ever made. The type is registered so that SCNetworkServiceGetTypeID gives a real id.
static const CFRuntimeClass serviceClass = {
	.version = 0,
	.className = "SCNetworkService",
};

static CFTypeID serviceTypeID = _kCFRuntimeNotATypeID;

static void serviceRegisterClass(void)
{
	serviceTypeID = _CFRuntimeRegisterClass(&serviceClass);
}

CFTypeID SCNetworkServiceGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, serviceRegisterClass);
	return serviceTypeID;
}

CFArrayRef SCNetworkServiceCopyAll(SCPreferencesRef prefs)
{
	return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}

CFStringRef SCNetworkServiceGetServiceID(SCNetworkServiceRef service)
{
	return NULL;
}

SCNetworkServiceRef SCNetworkServiceCopy(SCPreferencesRef prefs, CFStringRef serviceID)
{
    STUB();
    return NULL;
}

SCNetworkInterfaceRef SCNetworkServiceGetInterface(SCNetworkServiceRef service)
{
    STUB();
    return NULL;
}

struct __SCPreferences {
	CFRuntimeBase base;
	CFStringRef name;
	CFStringRef prefsID;
	SCPreferencesContext context;
#ifndef DARLING_NO_LIBDISPATCH
	dispatch_queue_t queue;
#endif
};

static pthread_mutex_t preferencesLock = PTHREAD_MUTEX_INITIALIZER;

static void preferencesFinalize(CFTypeRef cf)
{
	struct __SCPreferences* prefs = (struct __SCPreferences*) cf;

	if (prefs->name != NULL)
		CFRelease(prefs->name);
	if (prefs->prefsID != NULL)
		CFRelease(prefs->prefsID);
	if (prefs->context.release != NULL)
		prefs->context.release(prefs->context.info);
}

static CFStringRef preferencesCopyDescription(CFTypeRef cf)
{
	struct __SCPreferences* prefs = (struct __SCPreferences*) cf;

	return CFStringCreateWithFormat(NULL, NULL,
		CFSTR("<SCPreferences %p> {name = %@, id = %@}"), cf,
		(prefs->name != NULL) ? prefs->name : CFSTR(""),
		(prefs->prefsID != NULL) ? prefs->prefsID : CFSTR("[default]"));
}

static const CFRuntimeClass preferencesClass = {
	.version = 0,
	.className = "SCPreferences",
	.finalize = preferencesFinalize,
	.copyDebugDesc = preferencesCopyDescription,
};

static CFTypeID preferencesTypeID = _kCFRuntimeNotATypeID;

static void preferencesRegisterClass(void)
{
	preferencesTypeID = _CFRuntimeRegisterClass(&preferencesClass);
}

CFTypeID SCPreferencesGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, preferencesRegisterClass);
	return preferencesTypeID;
}

static Boolean isPreferences(SCPreferencesRef prefs)
{
	return prefs != NULL && CFGetTypeID(prefs) == SCPreferencesGetTypeID();
}

SCPreferencesRef SCPreferencesCreate(CFAllocatorRef allocator, CFStringRef name,
                                     CFStringRef prefsID)
{
	struct __SCPreferences* prefs;

	if (name == NULL || CFGetTypeID(name) != CFStringGetTypeID()) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}
	if (prefsID != NULL && CFGetTypeID(prefsID) != CFStringGetTypeID()) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}

	prefs = (struct __SCPreferences*) _CFRuntimeCreateInstance(allocator,
		SCPreferencesGetTypeID(),
		sizeof(struct __SCPreferences) - sizeof(CFRuntimeBase), NULL);
	if (prefs == NULL) {
		setSCError(kSCStatusFailed);
		return NULL;
	}

	prefs->name = CFStringCreateCopy(allocator, name);
	if (prefs->name == NULL) {
		CFRelease(prefs);
		setSCError(kSCStatusFailed);
		return NULL;
	}
	if (prefsID != NULL) {
		prefs->prefsID = CFStringCreateCopy(allocator, prefsID);
		if (prefs->prefsID == NULL) {
			CFRelease(prefs);
			setSCError(kSCStatusFailed);
			return NULL;
		}
	}

	setSCError(kSCStatusOK);
	return (SCPreferencesRef) prefs;
}

SCPreferencesRef SCPreferencesCreateWithAuthorization(CFAllocatorRef allocator,
                                                      CFStringRef name,
                                                      CFStringRef prefsID,
                                                      AuthorizationRef authorization)
{
	(void) authorization;
	return SCPreferencesCreate(allocator, name, prefsID);
}

// Darling has no preferences file that could change, so the callback is never called.
Boolean SCPreferencesSetCallback(SCPreferencesRef prefs, SCPreferencesCallBack callout,
                                 SCPreferencesContext* context)
{
	struct __SCPreferences* session = (struct __SCPreferences*) prefs;
	SCPreferencesContext new = { 0 }, old;

	(void) callout;
	if (!isPreferences(prefs)) {
		setSCError(kSCStatusNoPrefsSession);
		return FALSE;
	}
	if (context != NULL) {
		new = *context;
		if (new.retain != NULL)
			new.info = (void*) new.retain(new.info);
	}

	pthread_mutex_lock(&preferencesLock);
	old = session->context;
	session->context = new;
	pthread_mutex_unlock(&preferencesLock);

	if (old.release != NULL)
		old.release(old.info);
	return TRUE;
}

#ifndef DARLING_NO_LIBDISPATCH
Boolean SCPreferencesSetDispatchQueue(SCPreferencesRef prefs, dispatch_queue_t queue)
{
	struct __SCPreferences* session = (struct __SCPreferences*) prefs;
	dispatch_queue_t old;
	Boolean ok;

	if (!isPreferences(prefs)) {
		setSCError(kSCStatusNoPrefsSession);
		return FALSE;
	}

	// A queue can only be set when there is none, and only be removed when there is one.
	// A session with a queue keeps itself alive.
	pthread_mutex_lock(&preferencesLock);
	old = session->queue;
	ok = (queue == NULL) != (old == NULL);
	if (ok) {
		if (queue != NULL) {
			dispatch_retain(queue);
			CFRetain(prefs);
		}
		session->queue = queue;
	}
	pthread_mutex_unlock(&preferencesLock);

	if (!ok) {
		setSCError(kSCStatusInvalidArgument);
		return FALSE;
	}
	if (old != NULL) {
		dispatch_release(old);
		CFRelease(prefs);
	}
	return TRUE;
}
#endif

// Nothing is read from a file, so there are no old values to drop.
void SCPreferencesSynchronize(SCPreferencesRef prefs)
{
	if (!isPreferences(prefs))
		setSCError(kSCStatusNoPrefsSession);
}

struct __SCNetworkSet {
	CFRuntimeBase base;
	SCPreferencesRef prefs;
};

static void networkSetFinalize(CFTypeRef cf)
{
	struct __SCNetworkSet* set = (struct __SCNetworkSet*) cf;

	if (set->prefs != NULL)
		CFRelease(set->prefs);
}

static Boolean networkSetEqual(CFTypeRef cf1, CFTypeRef cf2)
{
	const struct __SCNetworkSet* s1 = (const struct __SCNetworkSet*) cf1;
	const struct __SCNetworkSet* s2 = (const struct __SCNetworkSet*) cf2;

	return s1 == s2 || s1->prefs == s2->prefs;
}

static CFHashCode networkSetHash(CFTypeRef cf)
{
	(void) cf;
	return CFHash(CFSTR("Automatic"));
}

static CFStringRef networkSetCopyDescription(CFTypeRef cf)
{
	const struct __SCNetworkSet* set = (const struct __SCNetworkSet*) cf;

	return CFStringCreateWithFormat(NULL, NULL,
		CFSTR("<SCNetworkSet %p> {prefs = %p}"), cf, set->prefs);
}

static const CFRuntimeClass networkSetClass = {
	.version = 0,
	.className = "SCNetworkSet",
	.finalize = networkSetFinalize,
	.equal = networkSetEqual,
	.hash = networkSetHash,
	.copyDebugDesc = networkSetCopyDescription,
};

static CFTypeID networkSetTypeID = _kCFRuntimeNotATypeID;

static void networkSetRegisterClass(void)
{
	networkSetTypeID = _CFRuntimeRegisterClass(&networkSetClass);
}

CFTypeID SCNetworkSetGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, networkSetRegisterClass);
	return networkSetTypeID;
}

static Boolean isNetworkSet(SCNetworkSetRef set)
{
	return set != NULL && CFGetTypeID(set) == SCNetworkSetGetTypeID();
}

SCNetworkSetRef SCNetworkSetCopyCurrent(SCPreferencesRef prefs)
{
	struct __SCNetworkSet* set;

	if (prefs == NULL) {
		setSCError(kSCStatusNoPrefsSession);
		return NULL;
	}
	if (!isPreferences(prefs)) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}

	set = (struct __SCNetworkSet*) _CFRuntimeCreateInstance(NULL,
		SCNetworkSetGetTypeID(),
		sizeof(struct __SCNetworkSet) - sizeof(CFRuntimeBase), NULL);
	if (set == NULL) {
		setSCError(kSCStatusFailed);
		return NULL;
	}

	set->prefs = CFRetain(prefs);
	setSCError(kSCStatusOK);
	return (SCNetworkSetRef) set;
}

CFArrayRef SCNetworkSetCopyServices(SCNetworkSetRef set)
{
	CFArrayRef services;

	if (!isNetworkSet(set)) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}

	services = CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
	setSCError(services != NULL ? kSCStatusOK : kSCStatusFailed);
	return services;
}

CFDictionaryRef SCPreferencesPathGetValue(SCPreferencesRef prefs, CFStringRef path)
{
    STUB();
    return NULL;
}

CFTypeID SCNetworkConnectionGetTypeID(void)
{
    STUB();
	return 0;
}

Boolean SCNetworkConnectionScheduleWithRunLoop(SCNetworkConnectionRef ref, CFRunLoopRef rl, CFStringRef rlMode)
{
    STUB();
	return 0;
}

Boolean SCNetworkConnectionUnscheduleFromRunLoop(SCNetworkConnectionRef ref, CFRunLoopRef rl, CFStringRef rlMode)
{
    STUB();
	return 0;
}

Boolean SCNetworkConnectionStop(SCNetworkConnectionRef ref, Boolean force)
{
    STUB();
	return 0;
}

Boolean SCNetworkConnectionStart(SCNetworkConnectionRef ref, CFDictionaryRef userOptions, Boolean linger)
{
    STUB();
	return 0;
}

Boolean
SCNetworkConnectionCopyUserPreferences		(
						CFDictionaryRef				  __nullable	selectionOptions,
						CFStringRef		__nonnull	* __nullable	serviceID,
						CFDictionaryRef		__nonnull	* __nullable	userOptions
						)			__OSX_AVAILABLE_STARTING(__MAC_10_3,__IPHONE_NA) {
    STUB();
	return 0;
}

SCNetworkConnectionRef SCNetworkConnectionCreateWithServiceID(CFAllocatorRef allocator, CFStringRef serviceID, SCNetworkConnectionCallBack cb, SCNetworkConnectionContext* ctxt)
{
    STUB();
	return NULL;
}

/*
 * SCNetworkReachability
 *
 * Darling has no configd to track network state, so a target's flags are
 * worked out when they are asked for: a UDP socket is connected towards
 * the target (connect() only selects a route, nothing is sent), and the
 * target is compared with the addresses and subnets of the interfaces.
 * A target given by name is not resolved; the route to a documentation
 * address (RFC 5737, RFC 3849) stands in for it.
 *
 * A scheduled target given by name is looked up, and the callback is called
 * once with the result. Later changes of the network are not reported, and
 * SCNetworkReachabilityGetFlags() keeps answering without the lookup.
 */
struct __SCNetworkReachability {
	CFRuntimeBase base;
	CFStringRef name;
	struct sockaddr_storage local;
	struct sockaddr_storage remote;
	Boolean hasLocal;
	Boolean hasRemote;
	SCNetworkReachabilityCallBack callout;
	SCNetworkReachabilityContext context;
	pthread_mutex_t lock;               // recursive, for what follows and the callback
	dispatch_queue_t queue;             // scheduled on this queue,
	CFRunLoopSourceRef source;          // or with this source
	CFMutableArrayRef runLoops;         // on these: run loop, mode, ...
	struct reachabilityLookup* lookup;  // until its result is reported
	SCNetworkReachabilityFlags flags;   // the result
	SCNetworkReachabilityFlags answer;  // the last one of SCNetworkReachabilityGetFlags()
	Boolean asked;                      // the client called that since it scheduled
};

static void reachabilityReleaseContext(struct __SCNetworkReachability* target)
{
	if (target->context.release != NULL && target->context.info != NULL)
		target->context.release(target->context.info);
	memset(&target->context, 0, sizeof(target->context));
	target->callout = NULL;
}

static void reachabilityFinalize(CFTypeRef cf)
{
	struct __SCNetworkReachability* target = (struct __SCNetworkReachability*) cf;

	if (target->name != NULL)
		CFRelease(target->name);
	reachabilityReleaseContext(target);
	pthread_mutex_destroy(&target->lock);
}

static CFStringRef reachabilityCopyDescription(CFTypeRef cf)
{
	struct __SCNetworkReachability* target = (struct __SCNetworkReachability*) cf;

	if (target->name != NULL)
		return CFStringCreateWithFormat(NULL, NULL,
			CFSTR("<SCNetworkReachability %p> {name = %@}"), cf, target->name);
	return CFStringCreateWithFormat(NULL, NULL,
		CFSTR("<SCNetworkReachability %p>"), cf);
}

static const CFRuntimeClass reachabilityClass = {
	.version = 0,
	.className = "SCNetworkReachability",
	.finalize = reachabilityFinalize,
	.copyDebugDesc = reachabilityCopyDescription,
};

static CFTypeID reachabilityTypeID = _kCFRuntimeNotATypeID;

static void reachabilityRegisterClass(void)
{
	reachabilityTypeID = _CFRuntimeRegisterClass(&reachabilityClass);
}

CFTypeID SCNetworkReachabilityGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, reachabilityRegisterClass);
	return reachabilityTypeID;
}

static socklen_t sockaddrLength(int family)
{
	switch (family) {
		case AF_INET:
			return sizeof(struct sockaddr_in);
		case AF_INET6:
			return sizeof(struct sockaddr_in6);
		default:
			return 0;
	}
}

// Copies an IPv4 or IPv6 address; anything else, or an address shorter
// than its family's sockaddr, is rejected.
static Boolean copySockaddr(struct sockaddr_storage* dst, const struct sockaddr* src)
{
	socklen_t len;

	if (src == NULL)
		return FALSE;
	len = sockaddrLength(src->sa_family);
	if (len == 0 || src->sa_len < len)
		return FALSE;

	memset(dst, 0, sizeof(*dst));
	memcpy(dst, src, len);
	dst->ss_len = len;
	return TRUE;
}

static struct __SCNetworkReachability* reachabilityCreate(CFAllocatorRef allocator)
{
	struct __SCNetworkReachability* target;
	pthread_mutexattr_t attr;

	target = (struct __SCNetworkReachability*) _CFRuntimeCreateInstance(allocator,
		SCNetworkReachabilityGetTypeID(),
		sizeof(struct __SCNetworkReachability) - sizeof(CFRuntimeBase), NULL);
	if (target == NULL)
		return NULL;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&target->lock, &attr);
	pthread_mutexattr_destroy(&attr);
	return target;
}

static Boolean isTarget(SCNetworkReachabilityRef target)
{
	return target != NULL && CFGetTypeID(target) == SCNetworkReachabilityGetTypeID();
}

SCNetworkReachabilityRef SCNetworkReachabilityCreateWithAddress(CFAllocatorRef allocator, const struct sockaddr* address)
{
	struct sockaddr_storage remote;
	struct __SCNetworkReachability* target;

	if (!copySockaddr(&remote, address))
		return NULL;

	target = reachabilityCreate(allocator);
	if (target == NULL)
		return NULL;
	target->remote = remote;
	target->hasRemote = TRUE;
	return (SCNetworkReachabilityRef) target;
}

SCNetworkReachabilityRef SCNetworkReachabilityCreateWithAddressPair(CFAllocatorRef allocator, const struct sockaddr* localAddress, const struct sockaddr* remoteAddress)
{
	struct sockaddr_storage local, remote;
	struct __SCNetworkReachability* target;

	if (localAddress == NULL && remoteAddress == NULL)
		return NULL;
	if (localAddress != NULL && !copySockaddr(&local, localAddress))
		return NULL;
	if (remoteAddress != NULL && !copySockaddr(&remote, remoteAddress))
		return NULL;

	target = reachabilityCreate(allocator);
	if (target == NULL)
		return NULL;
	if (localAddress != NULL) {
		target->local = local;
		target->hasLocal = TRUE;
	}
	if (remoteAddress != NULL) {
		target->remote = remote;
		target->hasRemote = TRUE;
	}
	return (SCNetworkReachabilityRef) target;
}

SCNetworkReachabilityRef SCNetworkReachabilityCreateWithName(CFAllocatorRef allocator, const char* nodeName)
{
	struct __SCNetworkReachability* target;

	if (nodeName == NULL)
		return NULL;

	target = reachabilityCreate(allocator);
	if (target == NULL)
		return NULL;
	target->name = CFStringCreateWithCString(allocator, nodeName, kCFStringEncodingUTF8);

	// A numeric address needs no name resolution.
	struct sockaddr_in* sin = (struct sockaddr_in*) &target->remote;
	struct sockaddr_in6* sin6 = (struct sockaddr_in6*) &target->remote;
	if (inet_pton(AF_INET, nodeName, &sin->sin_addr) == 1) {
		sin->sin_len = sizeof(*sin);
		sin->sin_family = AF_INET;
		target->hasRemote = TRUE;
	} else if (inet_pton(AF_INET6, nodeName, &sin6->sin6_addr) == 1) {
		sin6->sin6_len = sizeof(*sin6);
		sin6->sin6_family = AF_INET6;
		target->hasRemote = TRUE;
	}
	return (SCNetworkReachabilityRef) target;
}

static Boolean sameAddress(const struct sockaddr* a, const struct sockaddr* b)
{
	if (a->sa_family != b->sa_family)
		return FALSE;
	if (a->sa_family == AF_INET)
		return ((const struct sockaddr_in*) a)->sin_addr.s_addr
			== ((const struct sockaddr_in*) b)->sin_addr.s_addr;
	return memcmp(&((const struct sockaddr_in6*) a)->sin6_addr,
		&((const struct sockaddr_in6*) b)->sin6_addr, sizeof(struct in6_addr)) == 0;
}

static Boolean sameSubnet(const struct sockaddr* a, const struct sockaddr* b, const struct sockaddr* mask)
{
	const uint8_t *pa, *pb, *pm;
	size_t i, len;

	if (a->sa_family != b->sa_family || mask->sa_family != a->sa_family)
		return FALSE;
	if (a->sa_family == AF_INET) {
		pa = (const uint8_t*) &((const struct sockaddr_in*) a)->sin_addr;
		pb = (const uint8_t*) &((const struct sockaddr_in*) b)->sin_addr;
		pm = (const uint8_t*) &((const struct sockaddr_in*) mask)->sin_addr;
		len = sizeof(struct in_addr);
	} else {
		pa = (const uint8_t*) &((const struct sockaddr_in6*) a)->sin6_addr;
		pb = (const uint8_t*) &((const struct sockaddr_in6*) b)->sin6_addr;
		pm = (const uint8_t*) &((const struct sockaddr_in6*) mask)->sin6_addr;
		len = sizeof(struct in6_addr);
	}
	for (i = 0; i < len; i++) {
		if ((pa[i] & pm[i]) != (pb[i] & pm[i]))
			return FALSE;
	}
	return TRUE;
}

// kSCNetworkReachabilityFlagsIsLocalAddress for an address of one of the
// interfaces, kSCNetworkReachabilityFlagsIsDirect for that and for an
// address in the subnet of a broadcast or loopback interface.
static SCNetworkReachabilityFlags interfaceFlags(const struct sockaddr* address)
{
	struct ifaddrs *interfaces, *ifa;
	SCNetworkReachabilityFlags flags = 0;

	if (getifaddrs(&interfaces) != 0)
		return 0;
	for (ifa = interfaces; ifa != NULL; ifa = ifa->ifa_next) {
		if (ifa->ifa_addr == NULL || !(ifa->ifa_flags & IFF_UP)
			|| ifa->ifa_addr->sa_family != address->sa_family)
			continue;
		if (sameAddress(ifa->ifa_addr, address)) {
			flags = kSCNetworkReachabilityFlagsIsLocalAddress
				| kSCNetworkReachabilityFlagsIsDirect;
			break;
		}
		if (!(ifa->ifa_flags & IFF_POINTOPOINT) && ifa->ifa_netmask != NULL
			&& sameSubnet(ifa->ifa_addr, address, ifa->ifa_netmask))
			flags = kSCNetworkReachabilityFlagsIsDirect;
	}
	freeifaddrs(interfaces);
	return flags;
}

// Asks the kernel for a route from local (if given) to remote (if given).
// A local address must be one the socket can bind to.
static SCNetworkReachabilityFlags routeFlags(const struct sockaddr_storage* local, const struct sockaddr_storage* remote)
{
	int family = (remote != NULL) ? remote->ss_family : local->ss_family;
	SCNetworkReachabilityFlags flags = 0;
	int fd;

	fd = socket(family, SOCK_DGRAM, 0);
	if (fd < 0)
		return 0;

	if (local != NULL) {
		struct sockaddr_storage bound = *local;

		// Only the address matters, not whether the port is free.
		if (family == AF_INET)
			((struct sockaddr_in*) &bound)->sin_port = 0;
		else
			((struct sockaddr_in6*) &bound)->sin6_port = 0;
		if (bind(fd, (struct sockaddr*) &bound, sockaddrLength(family)) != 0)
			goto out;
	}

	if (remote != NULL) {
		if (connect(fd, (const struct sockaddr*) remote, sockaddrLength(family)) != 0)
			goto out;
		flags = kSCNetworkReachabilityFlagsReachable
			| interfaceFlags((const struct sockaddr*) remote);
	} else {
		flags = kSCNetworkReachabilityFlagsReachable;
	}

out:
	close(fd);
	return flags;
}

// RFC 5737 (TEST-NET-1) and RFC 3849 documentation addresses: never used
// on a real network, so connecting towards them follows the default route.
static void documentationAddress(int family, struct sockaddr_storage* address)
{
	memset(address, 0, sizeof(*address));
	if (family == AF_INET) {
		struct sockaddr_in* sin = (struct sockaddr_in*) address;
		sin->sin_len = sizeof(*sin);
		sin->sin_family = AF_INET;
		inet_pton(AF_INET, "192.0.2.1", &sin->sin_addr);
	} else {
		struct sockaddr_in6* sin6 = (struct sockaddr_in6*) address;
		sin6->sin6_len = sizeof(*sin6);
		sin6->sin6_family = AF_INET6;
		inet_pton(AF_INET6, "2001:db8::1", &sin6->sin6_addr);
	}
}

Boolean SCNetworkReachabilityGetFlags(SCNetworkReachabilityRef target, SCNetworkReachabilityFlags* flags)
{
	struct __SCNetworkReachability* ref = (struct __SCNetworkReachability*) target;
	struct sockaddr_storage address;

	if (!isTarget(target) || flags == NULL)
		return FALSE;

	if (ref->hasRemote || ref->hasLocal) {
		*flags = routeFlags(ref->hasLocal ? &ref->local : NULL,
			ref->hasRemote ? &ref->remote : NULL);
		return TRUE;
	}

	// A name: report whether there is a route to the Internet at all.
	documentationAddress(AF_INET, &address);
	*flags = routeFlags(NULL, &address) & kSCNetworkReachabilityFlagsReachable;
	if (*flags == 0) {
		documentationAddress(AF_INET6, &address);
		*flags = routeFlags(NULL, &address) & kSCNetworkReachabilityFlagsReachable;
	}
	pthread_mutex_lock(&ref->lock);
	ref->answer = *flags;
	ref->asked = TRUE;
	pthread_mutex_unlock(&ref->lock);
	return TRUE;
}

Boolean SCNetworkReachabilitySetCallback(SCNetworkReachabilityRef target, SCNetworkReachabilityCallBack callout, SCNetworkReachabilityContext* context)
{
	struct __SCNetworkReachability* ref = (struct __SCNetworkReachability*) target;
	SCNetworkReachabilityContext newContext;

	if (!isTarget(target))
		return FALSE;

	// Retain the new info before releasing the old one, they may be the same.
	memset(&newContext, 0, sizeof(newContext));
	if (callout != NULL && context != NULL) {
		newContext = *context;
		if (newContext.retain != NULL && newContext.info != NULL)
			newContext.info = (void*) newContext.retain(newContext.info);
	}
	pthread_mutex_lock(&ref->lock);
	reachabilityReleaseContext(ref);
	ref->callout = callout;
	ref->context = newContext;
	pthread_mutex_unlock(&ref->lock);
	return TRUE;
}

static void reachabilityCallOut(void* info)
{
	struct __SCNetworkReachability* target = (struct __SCNetworkReachability*) info;
	SCNetworkReachabilityContext context;
	SCNetworkReachabilityCallBack callout;
	SCNetworkReachabilityFlags flags;

	pthread_mutex_lock(&target->lock);
	if (target->queue == NULL && target->source == NULL) {
		// Unscheduled by another thread in the meantime.
		pthread_mutex_unlock(&target->lock);
		return;
	}
	context = target->context;
	callout = target->callout;
	flags = target->flags;
	if (context.retain != NULL && context.info != NULL)
		context.info = (void*) context.retain(context.info);
	pthread_mutex_unlock(&target->lock);

	if (callout != NULL)
		callout((SCNetworkReachabilityRef) target, flags, context.info);
	if (context.retain != NULL && context.release != NULL && context.info != NULL)
		context.release(context.info);
}

// Unscheduling the target clears it here, which cancels the lookup and its call. Until then
// the target is alive, as it is scheduled.
struct reachabilityLookup {
	struct __SCNetworkReachability* target;
	char name[];
};

static pthread_mutex_t lookupTargetLock = PTHREAD_MUTEX_INITIALIZER;

static struct __SCNetworkReachability* reachabilityCopyTarget(struct reachabilityLookup* lookup)
{
	struct __SCNetworkReachability* target;

	pthread_mutex_lock(&lookupTargetLock);
	target = lookup->target;
	if (target != NULL)
		CFRetain(target);
	pthread_mutex_unlock(&lookupTargetLock);
	return target;
}

// The target is locked.
static void reachabilityCancel(struct __SCNetworkReachability* target)
{
	if (target->lookup == NULL)
		return;
	pthread_mutex_lock(&lookupTargetLock);
	target->lookup->target = NULL;
	pthread_mutex_unlock(&lookupTargetLock);
	target->lookup = NULL;
}

#ifndef __ppc__ // Mac OS X 10.5 has no libdispatch.
static void reachabilityCallOutOnQueue(void* info)
{
	struct reachabilityLookup* lookup = (struct reachabilityLookup*) info;
	struct __SCNetworkReachability* target = reachabilityCopyTarget(lookup);
	Boolean current;

	if (target != NULL) {
		pthread_mutex_lock(&target->lock);
		current = target->lookup == lookup;
		if (current)
			target->lookup = NULL;
		pthread_mutex_unlock(&target->lock);
		if (current)
			reachabilityCallOut(target);
		CFRelease(target);
	}
	free(lookup);
}
#endif

static void* reachabilityLookUp(void* info)
{
	struct reachabilityLookup* lookup = (struct reachabilityLookup*) info;
	struct __SCNetworkReachability* target;
	struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_DGRAM };
	struct addrinfo *addresses = NULL, *ai;
	SCNetworkReachabilityFlags flags = 0;
	Boolean found, queued = FALSE;
	CFIndex i;

	found = getaddrinfo(lookup->name, NULL, &hints, &addresses) == 0;
	for (ai = found ? addresses : NULL; ai != NULL && flags == 0; ai = ai->ai_next) {
		struct sockaddr_storage address;

		if (copySockaddr(&address, ai->ai_addr))
			flags = routeFlags(NULL, &address);
	}
	if (found)
		freeaddrinfo(addresses);

	target = reachabilityCopyTarget(lookup);
	if (target != NULL) {
		pthread_mutex_lock(&target->lock);
		if (target->lookup == lookup) {
			target->flags = flags;
			// A client that already asked is only told what is new to it.
			if (found || !target->asked || flags != target->answer) {
				if (target->source != NULL) {
					CFRunLoopSourceSignal(target->source);
					for (i = 0; i < CFArrayGetCount(target->runLoops); i += 2)
						CFRunLoopWakeUp((CFRunLoopRef) CFArrayGetValueAtIndex(target->runLoops, i));
				}
#ifndef __ppc__
				else {
					dispatch_async_f(target->queue, lookup, reachabilityCallOutOnQueue);
					queued = TRUE;
				}
#endif
			}
			if (!queued)
				target->lookup = NULL;
		}
		pthread_mutex_unlock(&target->lock);
		CFRelease(target);
	}
	if (!queued)
		free(lookup);
	return NULL;
}

// The target is locked and has its queue or its source. It stays alive until it is unscheduled.
static Boolean reachabilityStart(struct __SCNetworkReachability* target)
{
	struct reachabilityLookup* lookup;
	pthread_attr_t attr;
	pthread_t thread;
	CFIndex size;
	int error;

	if (target->name != NULL && !target->hasRemote) {
		target->asked = FALSE;
		size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(target->name), kCFStringEncodingUTF8) + 1;
		lookup = (struct reachabilityLookup*) malloc(sizeof(*lookup) + size);
		if (lookup == NULL)
			return FALSE;
		CFStringGetCString(target->name, lookup->name, size, kCFStringEncodingUTF8);
		lookup->target = target;

		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		error = pthread_create(&thread, &attr, reachabilityLookUp, lookup);
		pthread_attr_destroy(&attr);
		if (error != 0) {
			free(lookup);
			return FALSE;
		}
		target->lookup = lookup;
	}
	CFRetain(target);
	return TRUE;
}

static void reachabilityForgetSource(struct __SCNetworkReachability* target)
{
	CFRunLoopSourceInvalidate(target->source);
	CFRelease(target->source);
	target->source = NULL;
	CFRelease(target->runLoops);
	target->runLoops = NULL;
}

static CFIndex reachabilityFindRunLoop(struct __SCNetworkReachability* target, CFRunLoopRef runLoop, CFStringRef mode)
{
	CFIndex i;

	for (i = 0; i < CFArrayGetCount(target->runLoops); i += 2) {
		if (CFEqual(CFArrayGetValueAtIndex(target->runLoops, i), runLoop)
			&& CFEqual(CFArrayGetValueAtIndex(target->runLoops, i + 1), mode))
			return i;
	}
	return -1;
}

Boolean SCNetworkReachabilityScheduleWithRunLoop(SCNetworkReachabilityRef target, CFRunLoopRef runLoop, CFStringRef runLoopMode)
{
	struct __SCNetworkReachability* ref = (struct __SCNetworkReachability*) target;
	CFRunLoopSourceContext context = {
		.info = ref,
		.retain = CFRetain,
		.release = CFRelease,
		.perform = reachabilityCallOut,
	};
	int error = kSCStatusInvalidArgument;
	Boolean ok;

	if (!isTarget(target) || runLoop == NULL || runLoopMode == NULL) {
		setSCError(error);
		return FALSE;
	}

	pthread_mutex_lock(&ref->lock);
	ok = ref->queue == NULL;
	if (ok && ref->source == NULL) {
		error = kSCStatusFailed;
		ref->source = CFRunLoopSourceCreate(NULL, 0, &context);
		ref->runLoops = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
		ok = reachabilityStart(ref);
		if (!ok)
			reachabilityForgetSource(ref);
	}
	if (ok) {
		CFRunLoopAddSource(runLoop, ref->source, runLoopMode);
		CFArrayAppendValue(ref->runLoops, runLoop);
		CFArrayAppendValue(ref->runLoops, runLoopMode);
	}
	pthread_mutex_unlock(&ref->lock);
	if (!ok)
		setSCError(error);
	return ok;
}

Boolean SCNetworkReachabilityUnscheduleFromRunLoop(SCNetworkReachabilityRef target, CFRunLoopRef runLoop, CFStringRef runLoopMode)
{
	struct __SCNetworkReachability* ref = (struct __SCNetworkReachability*) target;
	Boolean ok, last = FALSE;
	CFIndex i;

	if (!isTarget(target) || runLoop == NULL || runLoopMode == NULL) {
		setSCError(kSCStatusInvalidArgument);
		return FALSE;
	}

	pthread_mutex_lock(&ref->lock);
	ok = ref->source != NULL;
	i = ok ? reachabilityFindRunLoop(ref, runLoop, runLoopMode) : -1;
	if (i >= 0) {
		CFArrayRemoveValueAtIndex(ref->runLoops, i + 1);
		CFArrayRemoveValueAtIndex(ref->runLoops, i);
		if (reachabilityFindRunLoop(ref, runLoop, runLoopMode) < 0)
			CFRunLoopRemoveSource(runLoop, ref->source, runLoopMode);
		last = CFArrayGetCount(ref->runLoops) == 0;
		if (last) {
			reachabilityForgetSource(ref);
			reachabilityCancel(ref);
		}
	}
	pthread_mutex_unlock(&ref->lock);
	if (last)
		CFRelease(target);
	if (!ok)
		setSCError(kSCStatusInvalidArgument);
	return ok;
}

Boolean SCNetworkReachabilitySetDispatchQueue(SCNetworkReachabilityRef target, dispatch_queue_t queue)
{
#ifdef __ppc__
	return isTarget(target);
#else
	struct __SCNetworkReachability* ref = (struct __SCNetworkReachability*) target;
	dispatch_queue_t old = NULL;
	int error = kSCStatusInvalidArgument;
	Boolean ok;

	if (!isTarget(target)) {
		setSCError(error);
		return FALSE;
	}

	pthread_mutex_lock(&ref->lock);
	if (queue != NULL) {
		ok = ref->queue == NULL && ref->source == NULL;
		if (ok) {
			error = kSCStatusFailed;
			ref->queue = queue;
			ok = reachabilityStart(ref);
			if (ok)
				dispatch_retain(queue);
			else
				ref->queue = NULL;
		}
	} else {
		old = ref->queue;
		ok = old != NULL;
		if (ok) {
			ref->queue = NULL;
			reachabilityCancel(ref);
		}
	}
	pthread_mutex_unlock(&ref->lock);
	if (old != NULL) {
		dispatch_release(old);
		CFRelease(target);
	}
	if (!ok)
		setSCError(error);
	return ok;
#endif
}

CFStringRef SCDynamicStoreKeyCreateProxies(CFAllocatorRef allocator)
{
	return SCDynamicStoreKeyCreateNetworkGlobalEntity(allocator,
							  kSCDynamicStoreDomainState,
							  kSCEntNetProxies);
}

static pthread_once_t scErrorKeyOnce = PTHREAD_ONCE_INIT;
static pthread_key_t scErrorKey;
static int scErrorKeyStatus;

static void createSCErrorKey(void)
{
	scErrorKeyStatus = pthread_key_create(&scErrorKey, NULL);
}

void setSCError(int status)
{
	pthread_once(&scErrorKeyOnce, createSCErrorKey);
	if (scErrorKeyStatus == 0)
		pthread_setspecific(scErrorKey, (void*) (intptr_t) status);
}

int SCError(void)
{
	pthread_once(&scErrorKeyOnce, createSCErrorKey);
	if (scErrorKeyStatus != 0)
		return kSCStatusFailed;
	return (int) (intptr_t) pthread_getspecific(scErrorKey);
}

const char *SCErrorString(int status)
{
	size_t i;

	for (i = 0; i < nSC_ERRMSGS; i++) {
		if (sc_errmsgs[i].status == status) {
			return sc_errmsgs[i].message;
		}
	}
	if ((status > 0) && (status <= ELAST)) {
		return strerror(status);
	}
	if ((status >= BOOTSTRAP_SUCCESS) && (status <= BOOTSTRAP_NO_MEMORY)) {
		return bootstrap_strerror(status);
	}
	return mach_error_string(status);
}

/*
 * SCDynamicStore
 *
 * The framework uses a local session for its existing callers. A session
 * accepts notification keys and can be scheduled, but no change
 * notifications are delivered: the callout is never called and the run
 * loop source never fires. SCDynamicStoreCopyValue answers the global IPv4
 * and IPv6 state keys with the interface the kernel routes Internet
 * traffic through, and finds no value for any other key.
 */
struct __SCDynamicStore {
	CFRuntimeBase base;
	CFStringRef name;
	CFArrayRef notificationKeys;
	CFArrayRef notificationPatterns;
	SCDynamicStoreCallBack callout;
	SCDynamicStoreContext context;
};

static void storeFinalize(CFTypeRef cf)
{
	struct __SCDynamicStore* store = (struct __SCDynamicStore*) cf;

	if (store->name != NULL)
		CFRelease(store->name);
	if (store->notificationKeys != NULL)
		CFRelease(store->notificationKeys);
	if (store->notificationPatterns != NULL)
		CFRelease(store->notificationPatterns);
	if (store->context.release != NULL && store->context.info != NULL)
		store->context.release(store->context.info);
}

static CFStringRef storeCopyDescription(CFTypeRef cf)
{
	struct __SCDynamicStore* store = (struct __SCDynamicStore*) cf;

	return CFStringCreateWithFormat(NULL, NULL,
		CFSTR("<SCDynamicStore %p> {name = %@}"), cf,
		(store->name != NULL) ? store->name : CFSTR(""));
}

static const CFRuntimeClass storeClass = {
	.version = 0,
	.className = "SCDynamicStore",
	.finalize = storeFinalize,
	.copyDebugDesc = storeCopyDescription,
};

static CFTypeID storeTypeID = _kCFRuntimeNotATypeID;

static void storeRegisterClass(void)
{
	storeTypeID = _CFRuntimeRegisterClass(&storeClass);
}

CFTypeID SCDynamicStoreGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;

	pthread_once(&once, storeRegisterClass);
	return storeTypeID;
}

static Boolean isStore(SCDynamicStoreRef store)
{
	return store != NULL && CFGetTypeID(store) == SCDynamicStoreGetTypeID();
}

SCDynamicStoreRef SCDynamicStoreCreate(CFAllocatorRef allocator, CFStringRef name, SCDynamicStoreCallBack callout, SCDynamicStoreContext *context)
{
	struct __SCDynamicStore* store;

	store = (struct __SCDynamicStore*) _CFRuntimeCreateInstance(allocator,
		SCDynamicStoreGetTypeID(),
		sizeof(struct __SCDynamicStore) - sizeof(CFRuntimeBase), NULL);
	if (store == NULL)
		return NULL;

	if (name != NULL)
		store->name = CFStringCreateCopy(allocator, name);
	store->callout = callout;
	if (callout != NULL && context != NULL) {
		store->context = *context;
		if (store->context.retain != NULL && store->context.info != NULL)
			store->context.info = (void*) store->context.retain(store->context.info);
	}
	return (SCDynamicStoreRef) store;
}

SCDynamicStoreRef __nullable SCDynamicStoreCreateWithOptions(CFAllocatorRef __nullable allocator, CFStringRef name, CFDictionaryRef __nullable storeOptions, SCDynamicStoreCallBack __nullable callout, SCDynamicStoreContext* __nullable context)
{
	return SCDynamicStoreCreate(allocator, name, callout, context);
};

Boolean SCDynamicStoreSetDispatchQueue(SCDynamicStoreRef store, dispatch_queue_t queue)
{
	return isStore(store);
}

Boolean SCDynamicStoreSetNotificationKeys(SCDynamicStoreRef store, CFArrayRef __nullable keys, CFArrayRef __nullable patterns) {
	struct __SCDynamicStore* s = (struct __SCDynamicStore*) store;

	if (!isStore(store))
		return FALSE;

	if ((keys != NULL && CFGetTypeID(keys) != CFArrayGetTypeID())
			|| (patterns != NULL && CFGetTypeID(patterns) != CFArrayGetTypeID())) {
		setSCError(kSCStatusInvalidArgument);
		return FALSE;
	}

	// A broken pattern ends the request: what stands before it has replaced the old watches by then.
	CFIndex given = patterns != NULL ? CFArrayGetCount(patterns) : 0;
	CFIndex usable = patterns != NULL ? countLeadingStorePatterns(patterns) : 0;

	if (keys != NULL)
		CFRetain(keys);
	if (usable < given) {
		CFMutableArrayRef leading = CFArrayCreateMutableCopy(NULL, 0, patterns);
		CFArrayReplaceValues(leading, CFRangeMake(usable, given - usable), NULL, 0);
		patterns = leading;
	} else if (patterns != NULL)
		CFRetain(patterns);
	if (s->notificationKeys != NULL)
		CFRelease(s->notificationKeys);
	if (s->notificationPatterns != NULL)
		CFRelease(s->notificationPatterns);
	s->notificationKeys = keys;
	s->notificationPatterns = patterns;
	if (usable < given) {
		setSCError(kSCStatusInvalidArgument);
		return FALSE;
	}
	return TRUE;
}

static void storeSourcePerform(void* info)
{
}

CFRunLoopSourceRef SCDynamicStoreCreateRunLoopSource(CFAllocatorRef allocator, SCDynamicStoreRef store, CFIndex order)
{
	CFRunLoopSourceContext context;

	if (!isStore(store))
		return NULL;

	// The source keeps the session alive while it exists.
	memset(&context, 0, sizeof(context));
	context.info = (void*) store;
	context.retain = CFRetain;
	context.release = CFRelease;
	context.copyDescription = CFCopyDescription;
	context.perform = storeSourcePerform;
	return CFRunLoopSourceCreate(allocator, order, &context);
}

CFPropertyListRef SCDynamicStoreCopyValue(SCDynamicStoreRef store, CFStringRef key)
{
	if (key == NULL || CFGetTypeID(key) != CFStringGetTypeID())
		return NULL;
	if (store != NULL && !isStore(store))
		return NULL;
	return copyHostNetworkValue(key);
}

CFArrayRef SCDynamicStoreCopyKeyList(SCDynamicStoreRef store, CFStringRef pattern)
{
	if (store != NULL && !isStore(store)) {
		setSCError(kSCStatusNoStoreSession);
		return NULL;
	}
	if (pattern == NULL || CFGetTypeID(pattern) != CFStringGetTypeID()) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}

	CFDictionaryRef snapshot = copyHostNetworkState();
	if (snapshot == NULL) {
		setSCError(kSCStatusFailed);
		return NULL;
	}

	CFArrayRef keys = copyStoreKeys(snapshot, pattern, TRUE);
	CFRelease(snapshot);
	if (keys == NULL) {
		setSCError(kSCStatusFailed);
		return NULL;
	}

	setSCError(kSCStatusOK);
	return keys;
}

CFDictionaryRef SCDynamicStoreCopyMultiple(SCDynamicStoreRef store, CFArrayRef keys, CFArrayRef patterns)
{
	if (store != NULL && !isStore(store)) {
		setSCError(kSCStatusNoStoreSession);
		return NULL;
	}
	if ((keys != NULL && CFGetTypeID(keys) != CFArrayGetTypeID())
			|| (patterns != NULL && CFGetTypeID(patterns) != CFArrayGetTypeID())) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}

	CFDictionaryRef snapshot = copyHostNetworkState();
	if (snapshot == NULL) {
		setSCError(kSCStatusFailed);
		return NULL;
	}

	CFDictionaryRef values = copyStoreMatches(snapshot, keys, patterns);
	CFRelease(snapshot);

	setSCError(values != NULL ? kSCStatusOK : kSCStatusFailed);
	return values;
}

CFArrayRef SCDynamicStoreCopyConsoleInformation(SCDynamicStoreRef store)
{
	CFPropertyListRef console = SCDynamicStoreCopyValue(store, CFSTR("State:/Users/ConsoleUser"));
	CFArrayRef sessions = NULL;

	if (console != NULL) {
		if (CFGetTypeID(console) == CFDictionaryGetTypeID()) {
			CFTypeRef sessionInfo = CFDictionaryGetValue(console, CFSTR("SessionInfo"));
			if (sessionInfo != NULL && CFGetTypeID(sessionInfo) == CFArrayGetTypeID())
				sessions = CFRetain(sessionInfo);
		}
		CFRelease(console);
	}

	setSCError(sessions != NULL ? kSCStatusOK : kSCStatusNoKey);
	return sessions;
}

CFStringRef SCDynamicStoreKeyCreateComputerName(CFAllocatorRef allocator) {
	return SCDynamicStoreKeyCreate(allocator, CFSTR("%@/%@"),
				       kSCDynamicStoreDomainSetup, kSCCompSystem);
};

Boolean SCPreferencesSetComputerName(SCPreferencesRef	prefs, CFStringRef __nullable	name, CFStringEncoding	nameEncoding) {
	STUB();
	return FALSE;
};

Boolean SCPreferencesSetLocalHostName(SCPreferencesRef	prefs, CFStringRef __nullable	name) {
	STUB();
	return FALSE;
};

CFStringRef SCDynamicStoreKeyCreateConsoleUser(CFAllocatorRef allocator) {
	return SCDynamicStoreKeyCreate(allocator, CFSTR("%@/%@/%@"),
				       kSCDynamicStoreDomainState, kSCCompUsers,
				       kSCEntUsersConsoleUser);
};

CFStringRef SCDynamicStoreKeyCreateHostNames(CFAllocatorRef allocator) {
	return SCDynamicStoreKeyCreate(allocator, CFSTR("%@/%@/%@"),
				       kSCDynamicStoreDomainSetup, kSCCompNetwork,
				       kSCCompHostNames);
};

SCNetworkConnectionRef SCNetworkConnectionCreateWithService(CFAllocatorRef allocator, SCNetworkServiceRef service, SCNetworkConnectionCallBack callout, SCNetworkConnectionContext* context)
{
	STUB();
	return NULL;
}

CFArrayRef SCNetworkConnectionCopyAvailableServices(SCNetworkSetRef set)
{
	STUB();
	return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}

CFDictionaryRef SCNetworkConnectionCopyExtendedStatus(SCNetworkConnectionRef connection)
{
	STUB();
	return CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

CFDictionaryRef SCNetworkConnectionCopyStatistics(SCNetworkConnectionRef connection)
{
	STUB();
	return CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

SCNetworkServiceRef SCNetworkConnectionGetService(SCNetworkConnectionRef connection)
{
	STUB();
	return NULL;
}

SCNetworkConnectionStatus SCNetworkConnectionGetStatus(SCNetworkConnectionRef connection)
{
	STUB();
	return kSCNetworkConnectionInvalid;
}

// The Wi-Fi network's name and BSSID are the host's business; like macOS without the entitlement, report none.
CFDictionaryRef CNCopyCurrentNetworkInfo(CFStringRef interfaceName)
{
	return NULL;
}
