# Project status

vita2hos is discontinued. The fork was intended to continue the original project; [Vista](https://github.com/aks796/vista) is further along.

## Done

- Experimental groundwork exists for selected Vita imports, file mapping, thread synchronization, media handling, and GXM rendering/shader paths.
- Renderer work includes shader caches, texture/staging allocation reuse, and a framebuffer gamma correction exercised with owned fixtures.
- Focused host regressions remain for selected code paths, and some behavior was exercised on hardware.

## Not done

- Complete Vita API coverage, broad guest compatibility, reliable commercial-game operation, and performance parity are not established.
- Guest address-layout reliability, remaining graphical glitches, controller behavior, and acceptable gameplay performance remain unresolved.
- Hardware behavior and correctness are not established for all implemented paths.

A successful build or individual passing test is not a compatibility guarantee.
