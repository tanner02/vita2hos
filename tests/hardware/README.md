# 3D hardware smoke tests

This directory contains small Vita homebrew guests for targeted tests on a Nintendo Switch running a Debug build. They are experimental checks for individual APIs and rendering paths; a passing probe does not establish general application compatibility.

## Basic setup

1. Build with the repository's Debug preset and prepare a test title using the project's existing development setup.
2. Back up the runtime and guest files already on the SD card before replacing them.
3. Run only the probe named by the test. Preserve its report and runtime log with the source revision and device/software details.
4. Confirm the guest and title have exited before restoring files. Keep the normal homebrew menu available.

The `surface_probe` directory contains the owned graphics fixtures and their report verifiers. Other probe directories target particular APIs. Each guest's README, when present, describes its inputs and checks. No probe should be treated as a general compatibility suite.
