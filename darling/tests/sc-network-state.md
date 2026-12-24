# Network state in the dynamic store

`sc-network-state.c` reads the network state with `SCDynamicStoreCopyValue` and checks that it fits together the
way configd publishes it:

- `State:/Network/Global/IPv4` names `PrimaryInterface` and `PrimaryService`;
- the primary service is in `ServiceOrder` of `Setup:/Network/Global/IPv4`;
- `Setup:/Network/Service/<id>/Interface` has the primary interface as `DeviceName`;
- `State:/Network/Service/<id>/IPv4` names the interface and has addresses and subnet masks, and the router
  of the global state when it has one;
- `State:/Network/Interface` lists the interface, its `Link` is active and its `IPv4` entity has the address
  of the service.

The test is skipped on a host without an IPv4 route. It passes on macOS 26.7.3 (x86_64) and in Darling
(x86_64 and i386). Before the change the global state had only `PrimaryInterface` and none of the other keys
existed.
