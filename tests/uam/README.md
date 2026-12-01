# UAM host regressions

These offline tests exercise focused parts of the vendored UAM compiler using an existing Linux Meson/Ninja build. They do not establish Switch GPU behavior or application compatibility.

Initialize the Vita3K/UAM submodules, build UAM on Linux, then run:

```sh
python3 tests/uam/run.py --build /path/to/uam-build
python3 tests/uam/run.py --build /path/to/uam-build --fixture intervals --sanitize
python3 tests/uam/run-memory.py --build /path/to/uam-build --sanitize
python3 tests/uam/run-native-coordinates.py --build /path/to/uam-build
```

The first command checks instruction cloning. The interval fixture compares overlap indexing against an independent model. The memory writer check compares bounded DKSH output with the file writer and exercises buffer bounds. The coordinate regression checks the production compiler path. Some optional sanitizer flags may expose pre-existing UAM diagnostics; consult each runner's `--help` for supported options.
