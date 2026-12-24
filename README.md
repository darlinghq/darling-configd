# darling-configd

## Upstream URL

https://github.com/apple-oss-distributions/configd/tree/configd-1405.120.5

The tree is Apple's `configd` at Apple's newest release, `configd-1405.120.5`
(2026-06-15, `f6245c3`). The revision this tree used to carry was
`configd-1109.140.1` (2021-07-21, `a00ad1e`). `configd-1405.120.5` is the tip of Apple's
`rel/configd-1405` branch, one commit ahead of Apple's `main`
(`configd-1405.100.8`, `585b7f2`).

Darling's own part of the tree is the build (`CMakeLists.txt`,
`SystemConfiguration.fproj/CMakeLists.txt`) and `darling/` — the stub `SystemConfiguration`
framework, the `/etc/resolv.conf`-based `dnsinfo` implementation and the tests — plus
`SystemConfiguration.fproj/SCErrorMessages.h` and the `DARLING` guards in
`nwi/network_information.c`, `libSystemConfiguration/libSystemConfiguration_client.c` and
`SystemConfiguration.fproj/SCD.c`. `darling/notes/UPDATE_SOURCE.md` lists them.

## Updating Source

When updating the source code, make sure to refer to the [`Updating Sources`](https://docs.darlinghq.org/contributing/updating-sources/index.html#updating-sources) section from the Darling Docs website. Additional details (if any) can be found in [`darling/notes/UPDATE_SOURCE.md`](darling/notes/UPDATE_SOURCE.md).
