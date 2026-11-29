# Network control

NetCtl owns an eight-slot Internet callback table. Registration returns the
lowest free slot, preserves each function/argument pair, and reports table
exhaustion. Unregister distinguishes an invalid ID from an empty slot.
Termination clears registrations and pending observations before reinitializing
a new session.

`sceNetCtlCheckCallback` dispatches synchronously on its calling thread.
A recursive guard serializes dispatch and callback-table mutation. A callback
can query network state and unregister itself. Unregistering from another
thread waits for the active callback to return, so its argument can be released
after unregister completes. Dispatch uses live slots in ascending order.
Reentrant Term/Init changes the session generation and ends the old dispatch.
Recursive CheckCallback defers further delivery to a subsequent outer call.

HLE cleanup frames release the dispatch guard before a guest thread exits.
The thread manager abandons these host-owned frames after exit-event handlers
and before native `threadExit`. Normal callback return pops the frame. This
also covers ExitProcess's existing current-thread exit path.

The Horizon adapter queries actual NIFM connection status. Its initial
connected observation queues an IP-obtained event (3); loss of observed
availability queues a disconnected event (1), with a not-connected result.
Repeated observations of the same state create no new event. Pending event
types coalesce and are delivered in numeric order. These initial-observation
and coalescing rules are host-adapter policies; exact Vita service-daemon
queue timing remains unverified. NIFM's four unknown connecting statuses
retain the existing guest CONNECTING mapping. Query failure preserves outputs
and pending observations.

GetResult validates initialization, output storage and event type. It returns
the cached result for an observed event; unobserved event types return
NOT_AVAIL without modifying output. Exact pre-event Vita daemon behavior
remains unverified.

GetInfo supports IPv4 address, subnet mask, gateway, primary DNS and secondary
DNS (codes 15–19) from `nifmGetCurrentIpConfigInfo`, using the installed SDK's
five address-output pointers. Each address retains its `struct in_addr` byte
representation when formatted as text. Successful
calls publish a zero-initialized 256-byte SceNetCtlInfo snapshot. Failed calls
preserve output. Other valid info codes and NAT discovery currently report
NOT_AVAIL; invalid codes, pointers and NAT structure sizes receive their
corresponding errors. No synthetic SSID, MAC address or NAT value is returned.

Static firmware inspection establishes the eight-slot allocation/error paths,
live-slot dispatch, recursive callback guard and initialization checks. Full
provider evidence is retained privately in `work/netcheck-provider-rea`.
The checked source ABI is also documented by the
[VitaSDK NetCtl header](https://docs.vitasdk.org/netctl_8h_source.html).
No firmware bytes or decompiled bodies are included in the repository.

Host ASan/UBSan and ARM UBSan checks cover errors, slot reuse, state/result
observations, guarded IPv4 output, callback reentry, session replacement,
concurrent unregister and callback-thread exit. Thread-runtime integration
checks that nested cleanup frames are abandoned before explicit guest exit.
The owned public-API Switch probe passed all 47 ordered checks on runtime
`9f97e7f`. It verified all eight callbacks and opaque arguments, self-unregister,
no duplicate delivery, term/reinitialization, full guarded IPv4 snapshots,
and a native TCP bind/getsockname round trip using the reported interface
address. A worker callback called ExitThread(73); the main thread joined and
deleted it, then successfully unregistered the callback, establishing that
the dispatch guard was released. The fresh report SHA256 was
`4bc43989ffcf8709517123153e217480446e7ab44e3e8f96dfcfc2db764ba533`.
The native process returned zero and HOME showed A Start. This tests the
connected host adapter; network loss/reconnect timing remains unverified.
See `tests/hardware/net_control_probe` for the owned fixture and strict verifier.

Adhoc control, complete connection-error attribution, additional information
codes, NAT discovery and PSN authentication remain unfinished. The separate
network-check dialog still has incomplete parameter/result handling; this
change does not establish a fix for the game's loading stall.
