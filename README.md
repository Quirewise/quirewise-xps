# Quirewise XPS

XPS FixedPage provider for Quirewise.

CMake target: `Quirewise::Xps`
Public header: `quirewise/xps/xps.h`

## Build

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DQUIREWISE_CORE_SOURCE_DIR=../quirewise-core `
  -DQUIREWISE_BASE_SOURCE_DIR=../quirewise-base
cmake --build build
ctest --test-dir build --output-on-failure
```

Part of the Quirewise 15-package source tree. See the workspace README for the full build and release instructions.

## M5 optional QWIR and generic Graphics target

The default build above is unchanged. An experimental M5 candidate surface is
available separately with `-DQUIREWISE_XPS_BUILD_QWIR=ON`, yielding
`Quirewise::XpsQwir` and `include/quirewise/xps/xps_ir.h`. It imports XPS into
the `org.quirewise.xps` QWIR dialect and projects supported pages to a
finished `QgrDisplayList` for any registered Render backend, including
embedded plain TrueType glyph outlines, and rebuilds deterministic XPS
packages for the supported model without PDF or the PDF SDK. See
[docs/M5-XPS-QWIR.md](docs/M5-XPS-QWIR.md).
