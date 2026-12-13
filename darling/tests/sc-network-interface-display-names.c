/* Copyright (C) 2026 Lubos Dolezel. */
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <dlfcn.h>
#include <net/if.h>
#include <stdio.h>

typedef CFStringRef (*NameQuery)(SCNetworkInterfaceRef);
typedef CFTypeID (*TypeQuery)(void);

int main(void)
{
    NameQuery getName = (NameQuery)dlsym(RTLD_DEFAULT, "SCNetworkInterfaceGetLocalizedDisplayName");
    TypeQuery getType = (TypeQuery)dlsym(RTLD_DEFAULT, "SCNetworkInterfaceGetTypeID");
    if (!getName || !getType) return 2;

    CFArrayRef first = SCNetworkInterfaceCopyAll();
    CFArrayRef second = SCNetworkInterfaceCopyAll();
    if (!first || !second) return 3;
    CFIndex count = CFArrayGetCount(first);
    CFIndex ethernet = 0;
    for (CFIndex index = 0; index < count; ++index) {
        SCNetworkInterfaceRef interface = CFArrayGetValueAtIndex(first, index);
        if (CFGetTypeID(interface) != getType()) return 4;
        if (!CFArrayContainsValue(second, CFRangeMake(0, CFArrayGetCount(second)), interface)) return 5;
        CFStringRef name = SCNetworkInterfaceGetBSDName(interface);
        char buffer[IFNAMSIZ];
        if (!name || !CFStringGetCString(name, buffer, sizeof buffer, kCFStringEncodingUTF8) ||
            !if_nametoindex(buffer)) return 6;
        CFStringRef display = getName(interface);
        if (!display || !CFStringGetLength(display)) return 7;
        if (CFEqual(SCNetworkInterfaceGetInterfaceType(interface), kSCNetworkInterfaceTypeEthernet)) {
            CFStringRef address = SCNetworkInterfaceGetHardwareAddressString(interface);
            if (!address || CFStringGetLength(address) != 17) return 8;
            ++ethernet;
        }
    }
    CFRelease(first);
    CFRelease(second);
    if (!ethernet || getName(NULL)) return 9;
    printf("PASS validated %ld network interfaces including %ld Ethernet links\n", count, ethernet);
    return 0;
}
