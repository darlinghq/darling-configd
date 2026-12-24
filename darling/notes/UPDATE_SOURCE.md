# What Darling adds on top of Apple's `configd` tree

This repository is Apple's `configd` source (today `configd-1405.120.5`) plus a small Darling
delta. A source update has to keep that delta, so this file lists it. It is short enough to check
by hand:

    diff -rq <apple checkout> <this repository>

## Darling files (Apple's tree does not have them)

| path | what it is |
|---|---|
| `CMakeLists.txt` | builds `libsystem_configuration.dylib` from the four sources below |
| `SystemConfiguration.fproj/CMakeLists.txt` | builds the stub `SystemConfiguration` framework; all of Apple's real framework sources are commented out |
| `darling/src/SystemConfiguration.fproj/stubs.c`, `stubs.cpp`, `network-interface.c` | the stub framework: reachability, dynamic store, preferences, proxies, interface listing |
| `darling/src/dnsinfo/dnsinfo.c` | `dns_configuration_copy()` and friends, from `/etc/resolv.conf` |
| `darling/tests/` | `dns-notify-key.rb`, the `sc-network-*.c` tests and their notes |
| `SystemConfiguration.fproj/SCErrorMessages.h` | Apple's `sc_errmsgs[]` table, lifted out of `SCD.c` so `stubs.c` and `SCD.c` share one copy |
| `README.md`, `.gitignore` | repository housekeeping |

## Darling hunks in Apple's files

| file | hunk |
|---|---|
| `nwi/network_information.c` | `#ifdef DARLING` os_log text, and an extra `if (!libSC_info_available()) return NULL;` guard in `nwi_state_copy()` |
| `libSystemConfiguration/libSystemConfiguration_client.c` | `#ifdef DARLING` `_available = FALSE` — Darling does not build the NetworkInformation XPC server |
| `SystemConfiguration.fproj/SCD.c` | `#include "SCErrorMessages.h"` instead of the inline `sc_errmsgs[]` table |

The first two files are built, so those guards are what make them behave under Darling.

## Not Darling's

Everything else is Apple's, unchanged. The parts of Apple's tree that Darling does not build (the
`configd` daemon, the plugins, `scutil`, `sctest`, `netconfig`, ...) are kept exactly as they come
from Apple's tarball, so the next update is a plain re-import plus this delta.
