# SCDynamicStore notification calls on the host network state

`sc-store-notify.c` creates an SCDynamicStore session (whose reads are served by the host network state), sets, replaces
and clears its notification keys and patterns, reads the notified keys (an empty array while nothing changes) and installs
the notifier through a run loop source for 2.5 seconds without a callback. The same program passes on macOS 26.7.3 (x86_64).

Build against CoreFoundation and SystemConfiguration and run it in the guest. Before the change `SCDynamicStoreSetNotificationKeys`
failed with "(ipc/mig) bad request message ID" because the daemon only served the read routines, and a caller that
asserts on it (the Simulator runtime's configd_sim) aborted.
