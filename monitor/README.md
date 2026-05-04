# monitor

PlatformIO `DeviceMonitorFilter` for prettifying ESP32-C3 crash output.

`filter_c3_exception_decoder.py` plugs into `pio device monitor` — when an
ESP32-C3 panics, the filter intercepts the `Backtrace:` line, calls
`addr2line` against the build's `.elf`, and rewrites the addresses into
human-readable `function.cpp:line` references inline with the serial
stream.

Activated via `monitor_filters = c3_exception_decoder` in a board's
`platformio.ini` (or the matching variant ini), or via
`pio device monitor --filter c3_exception_decoder` on the command line.

The C3-specific filter exists because upstream PlatformIO ships an
exception decoder for ESP32 (Xtensa) but not for ESP32-C3 (RISC-V).
This file is upstream PlatformIO's general decoder repurposed for the
C3 register layout.
