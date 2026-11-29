# Native controller setup on ARM32

HID command 102 registers the supported controller ID list. The native helper sends player one and handheld as two explicit `uint32_t` values, followed by standard controller-style configuration. It preserves the existing sampler and Vita button/axis mapping. Configuration errors propagate to controller initialization instead of starting a sampler after failed setup.

The installed toolchain stores `HidNpadIdType` in one byte. The linked SDK `padConfigureInput` builds a byte array, and its `hidSetSupportedNpadIdType` places the unscaled element count in the IPC pointer-buffer size. Upstream [libnx HID code](https://github.com/switchbrew/libnx/blob/master/nx/source/services/hid.c) derives this size from `count * sizeof(HidNpadIdType)`; native protocol widths must be preserved independently of a C enum's storage. The runtime helper sends eight bytes for IDs 0 and 32. It does not modify the SDK installation.

`tests/host/native_pad.c` exercises the actual helper with a narrow ID model, synchronous wire-byte capture, resource-user ID, PID/attribute checks, ordering and IPC/style failures. The controller-provider tests cover initialization failure and recovery as well as existing history, mapping and sampler ownership. These host checks do not establish physical controller recovery; that requires console presence and button-delivery evidence.
