# SCNetworkService type and empty service list

`sc-network-service.c` checks that `SCNetworkServiceGetTypeID()` is a registered type named `SCNetworkService` (the
description `CFCopyTypeIDDescription` gives on macOS 26.7.3), that `SCNetworkServiceCopyAll()` returns an array (empty
here, as there are no network interfaces to build services from) and that `SCNetworkInterfaceGetHardwareAddressString(NULL)`
is NULL.

Build against CoreFoundation and SystemConfiguration and run it in the guest. Before the change the program does not link
(`SCNetworkServiceGetTypeID`, `SCNetworkServiceCopyAll` and `SCNetworkInterfaceGetHardwareAddressString` are undefined).
