# Notification routines of the dynamic-store service

`sc-store-notify.c` speaks to `com.apple.SystemConfiguration.configd` with the MIG user stubs generated from `config.defs`
(include the framework's build directory and its source directory, see the header of the program). It opens a session, sets,
adds and removes watched keys and patterns, reads the changed keys (none while nothing changes), registers and cancels one
notification port, waits 2.5 seconds for a message that must not come, and checks the status codes of misuse
(`kSCStatusKeyExists`, `kSCStatusNoKey`, `kSCStatusInvalidArgument`, `kSCStatusNotifierActive`, `kSCStatusNoStoreSession`).

The public calls on macOS 26.7.3 (`SCDynamicStoreSetNotificationKeys` with keys and patterns, replacing and clearing them,
`SCDynamicStoreCopyNotifiedKeys` returning an empty array, a run loop source that does not call back in 2.5 seconds) were
checked with a separate program; the service-level status codes follow the open-source configd.

Before the change the service answered every notification routine with "bad request message ID" (the program prints several
FAIL lines), and a client that asserts on the result of `SCDynamicStoreSetNotificationKeys` (the iOS Simulator runtime's
configd_sim) aborted.
