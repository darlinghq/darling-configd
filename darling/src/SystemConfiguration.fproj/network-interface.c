/* Copyright (C) 2026 Lubos Dolezel. */
#include <CoreFoundation/CFRuntime.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <SystemConfiguration/SCNetworkConfiguration.h>
#include <pthread.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <stdint.h>
#include <stddef.h>

__attribute__((visibility("hidden"))) extern void setSCError(int status);

struct __SCNetworkInterface {
	CFRuntimeBase base;
	CFStringRef bsdName;
	CFStringRef type;
	CFStringRef displayName;
	CFStringRef hardwareAddress;
};

static CFTypeID interfaceTypeID = _kCFRuntimeNotATypeID;

static void interfaceFinalize(CFTypeRef object)
{
	SCNetworkInterfaceRef interface = object;
	if (interface->bsdName != NULL)
		CFRelease(interface->bsdName);
	if (interface->displayName != NULL)
		CFRelease(interface->displayName);
	if (interface->hardwareAddress != NULL)
		CFRelease(interface->hardwareAddress);
}

static Boolean interfaceEqual(CFTypeRef left, CFTypeRef right)
{
	SCNetworkInterfaceRef lhs = left;
	SCNetworkInterfaceRef rhs = right;
	return CFEqual(lhs->bsdName, rhs->bsdName) && CFEqual(lhs->type, rhs->type);
}

static CFHashCode interfaceHash(CFTypeRef object)
{
	SCNetworkInterfaceRef interface = object;
	return CFHash(interface->bsdName);
}

static void interfaceRegisterClass(void)
{
	static const CFRuntimeClass interfaceClass = {
		.className = "SCNetworkInterface",
		.finalize = interfaceFinalize,
		.equal = interfaceEqual,
		.hash = interfaceHash,
	};
	interfaceTypeID = _CFRuntimeRegisterClass(&interfaceClass);
}

CFTypeID SCNetworkInterfaceGetTypeID(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, interfaceRegisterClass);
	return interfaceTypeID;
}

static Boolean isInterface(SCNetworkInterfaceRef interface)
{
	return interface != NULL && CFGetTypeID(interface) == SCNetworkInterfaceGetTypeID();
}

static CFStringRef copyHardwareAddress(const struct sockaddr_dl *link)
{
	if (link->sdl_alen == 0 || offsetof(struct sockaddr_dl, sdl_data) + link->sdl_nlen + link->sdl_alen > link->sdl_len)
		return NULL;

	static const char digits[] = "0123456789abcdef";
	const uint8_t *bytes = (const uint8_t *)LLADDR(link);
	char text[3 * UINT8_MAX];
	for (size_t i = 0; i < link->sdl_alen; ++i) {
		text[3 * i] = digits[bytes[i] >> 4];
		text[3 * i + 1] = digits[bytes[i] & 15];
		text[3 * i + 2] = ':';
	}
	text[3 * link->sdl_alen - 1] = '\0';
	return CFStringCreateWithCString(NULL, text, kCFStringEncodingASCII);
}

static struct __SCNetworkInterface *interfaceCreate(const struct ifaddrs *entry)
{
	const struct sockaddr_dl *link = (const struct sockaddr_dl *)entry->ifa_addr;
	CFStringRef type;
	switch (link->sdl_type) {
	case IFT_ETHER: type = kSCNetworkInterfaceTypeEthernet; break;
	case IFT_PPP: type = kSCNetworkInterfaceTypePPP; break;
	case IFT_IEEE1394: type = kSCNetworkInterfaceTypeFireWire; break;
	case IFT_L2VLAN: type = kSCNetworkInterfaceTypeVLAN; break;
	default: return NULL;
	}

	CFStringRef bsdName = CFStringCreateWithCString(NULL, entry->ifa_name, kCFStringEncodingUTF8);
	if (bsdName == NULL)
		return NULL;
	struct __SCNetworkInterface *interface = (struct __SCNetworkInterface *)_CFRuntimeCreateInstance(NULL,
		SCNetworkInterfaceGetTypeID(), sizeof(*interface) - sizeof(CFRuntimeBase), NULL);
	if (interface == NULL) {
		CFRelease(bsdName);
		return NULL;
	}
	interface->bsdName = bsdName;
	interface->type = type;
	CFBundleRef bundle = CFBundleGetBundleWithIdentifier(CFSTR("com.apple.SystemConfiguration"));
	interface->displayName = bundle != NULL ? CFBundleCopyLocalizedString(bundle, type, type, NULL) : CFRetain(type);
	interface->hardwareAddress = copyHardwareAddress(link);
	return interface;
}

CFArrayRef SCNetworkInterfaceCopyAll(void)
{
	struct ifaddrs *entries;
	CFMutableArrayRef interfaces = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	if (interfaces != NULL && getifaddrs(&entries) == 0) {
		for (const struct ifaddrs *entry = entries; entry != NULL; entry = entry->ifa_next) {
			if (entry->ifa_addr == NULL || entry->ifa_addr->sa_family != AF_LINK ||
			    entry->ifa_addr->sa_len < offsetof(struct sockaddr_dl, sdl_data) ||
			    (entry->ifa_flags & IFF_LOOPBACK))
				continue;
			struct __SCNetworkInterface *interface = interfaceCreate(entry);
			if (interface != NULL) {
				CFArrayAppendValue(interfaces, interface);
				CFRelease(interface);
			}
		}
		freeifaddrs(entries);
	}
	return interfaces;
}

CFStringRef SCNetworkInterfaceGetBSDName(SCNetworkInterfaceRef interface)
{
	return isInterface(interface) ? interface->bsdName : NULL;
}

CFStringRef SCNetworkInterfaceGetInterfaceType(SCNetworkInterfaceRef interface)
{
	return isInterface(interface) ? interface->type : NULL;
}

CFStringRef SCNetworkInterfaceGetLocalizedDisplayName(SCNetworkInterfaceRef interface)
{
	return isInterface(interface) ? interface->displayName : NULL;
}

CFStringRef SCNetworkInterfaceGetHardwareAddressString(SCNetworkInterfaceRef interface)
{
	return isInterface(interface) ? interface->hardwareAddress : NULL;
}

SCNetworkInterfaceRef SCNetworkInterfaceGetInterface(SCNetworkInterfaceRef interface)
{
	if (!isInterface(interface)) {
		setSCError(kSCStatusInvalidArgument);
		return NULL;
	}
	return NULL;
}
