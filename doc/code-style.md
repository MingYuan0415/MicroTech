# Coding Style

Applies to project-owned code (every source file under `main/`, `tests/`,
`sim/`, `firmware/`, and `layers/` except third-party libraries). Rules have
three tiers:

- **MUST** — mandatory; formatting/build automation or review rejects a
  violation;
- **MUST NOT** — red line, the behavior is forbidden;
- **SHOULD** — review preference; a justified exception is allowed when stated.

AStyle only handles layout (indentation, spacing, line breaks). It does not cover
naming, Doxygen, logging, or error cleanup; check those by hand. All examples are
taken from real repository code.

## 1. Naming

### 1.1 Directories and Files

[MUST] New C source file names and component-private source directories are
lowercase with words joined by `_`; avoid generic, high-frequency names. Board,
product, and repository directories keep their registered names. Examples:
`bsp_audio.h`, `mt_log.h`, `app_runtime.c`.

### 1.2 Macros and Constants

[MUST] Macro and enum constant names (including function-like macros) are
UPPER_SNAKE: `TRUE`, `DBG_ERROR`, `LOG_E`.

### 1.3 Types

[MUST] Struct names are lower_snake, and the typedef name is the struct name plus
`_t`, in non-pointer form:

```c
typedef struct system_pm_wake_event
{
    /* ... */
} system_pm_wake_event_t;
```

[MUST NOT] Use pointer typedefs for project-owned data structures
(`typedef struct x *x_t;`); always write pointers explicitly as `x_t *p`.
Repository example: `system_pm_config_t *config`. Exceptions: opaque/handle
typedefs that are part of an existing interface (for example
`esp_timer_handle_t` or `event_bus_msg_id_t`), function-pointer and callback
typedefs, and compatibility aliases that mirror external SDK types.

### 1.4 Functions

[MUST] Function names are lower_snake; a public API MUST be declared in a header;
an empty parameter list is written as explicit `void`:

```c
esp_err_t bsp_audio_start(void);
```

[MUST] File-static functions take an underscore prefix in the form
`_<module>_<action>`, except host test entry points under `tests/`
directories, which use the `static void test_<name>(void)` convention (for
example `calculator_math_test.c`). Test helper functions still use the
underscore form:

```c
static esp_err_t _app_runtime_rtc_alarm_configure(void);
```

[MUST] Object methods are named `<object>_<verb phrase>`, for example
`bsp_audio_start()`, `wifi_service_stop()`,
`app_runtime_pm_build_system_config()`.

## 2. File Organization

### 2.1 Headers

[MUST] Use a unique include guard with `__` on both sides of the identifier:

```c
#ifndef __BSP_AUDIO_H__
#define __BSP_AUDIO_H__
/* ... */
#endif /* __BSP_AUDIO_H__ */
```

[MUST] A header is self-contained: it includes its own dependencies and compiles
on its own. It holds types, constants, and API declarations; it does not define
non-inline function bodies or mutable static variables. Internal headers may use
`static inline` helpers. Wrap the content in `extern "C"` (an `#ifdef
__cplusplus` guard) so C++ host tests can include it.

[MUST NOT] Define `DBG_TAG` in a header (see the logging section) or implement a
non-inline function body there.

### 2.2 Source Files

[MUST] A `.c` file that uses logging defines `DBG_TAG` at the top before
including `mt_log.h`. `DBG_LVL` is optional and follows the logging section.

### 2.3 Module Boundaries

- Line count is only a maintainability review signal; about 1000 lines is the
  review threshold. There is no hard cap and it is not a CI failure condition.
- Split by responsibility, state ownership, dependency direction, and independent
  testability. Do not split one state machine, a shared invariant, or a
  reverse-order cleanup chain only to reduce line count, and do not introduce a
  cross-file mutable global or a broad internal API to do so.
- After a split, all of the following MUST hold: single state ownership,
  one-directional dependencies, narrower interfaces. When any condition fails,
  keep the cohesive implementation and organize it with short functions and
  clear sectioning.

### 2.4 Line Width

[SHOULD] Soft limit of 100 columns. Long string literals and Doxygen comments may
exceed it; prefer breaking the line over truncating the meaning.

## 3. Layout

### 3.1 Indentation and Braces

[MUST] 4-space indentation, no tabs; braces on their own line (Allman style):

```c
if (condition)
{
    /* ... */
}
```

[MUST] The only exception is `switch`: `case` aligns with `switch` and the branch
body is indented:

```c
switch (value)
{
case 1:
    break;
default:
    break;
}
```

[MUST] Continuation-line indentation follows AStyle output; do not adjust it by
hand. When a line break occurs inside parentheses, the continuation aligns with
the first character after the opening parenthesis; if that alignment would exceed
column 44, it degrades to the statement indent plus 4 spaces.

[MUST] Never more than two consecutive blank lines.

### 3.2 Spacing

[MUST] Put one space between `if`, `for`, `while`, `switch` and their
parentheses; one space on both sides of a binary operator; no space inside the
parentheses:

```c
if (x <= y)     /* valid */
if ( x <= y )   /* invalid: space inside parentheses */
for (size_t i = 0; i < n; ++i)
```

[MUST] No space before the parenthesis of a function call: `foo(x)`.

[MUST] Increment and decrement use the prefix form without a space: `++i`, never
`i ++`. AStyle's `--pad-oper` does not add a space for `++`.

## 4. Comments

[SHOULD] New comments are written in English. Existing Chinese comments may stay
until the file is touched, but a single file MUST NOT mix the two languages in
prose comments. Quoted product strings keep their shipped language.

[MUST] A comment explains what or why, it does not translate the code line by
line. Statement comments go above or to the right of the statement; do not
over-comment, only flag the key points.

[MUST] Public APIs and structs in headers carry Doxygen: at least `@brief`, plus
`@param` and `@return` when there are parameters or a return value; add `@note`,
`@see`, and `@warning` as needed. Document struct members at their definition when
warranted.

A concise function uses a single-line `@brief` (`bsp_audio.h`):

```c
/** @brief Report whether board audio is initialized and may be started. */
bool bsp_audio_is_available(void);
```

The multi-paragraph template for a complex API (`bsp_audio.h`):

```c
/**
 * @brief Change the PCM format while the device is stopped.
 *
 * The sample rate and MCLK ratio must match an ES8311 clock-table entry.
 *
 * @param config is copied by the BSP.
 * @return ESP_OK on success; ESP_ERR_INVALID_ARG for an unsupported format;
 *         ESP_ERR_INVALID_STATE while running.
 */
esp_err_t bsp_audio_configure(const bsp_audio_config_t *config);
```

Separate the description of each element with a blank line and align the first
column.

## 5. Logging

[MUST] Project code logs through `LOG_E`, `LOG_W`, `LOG_I`, `LOG_D`, and
`LOG_V`. Target builds map them through `mt_log.h`; host tests may supply
equivalent test doubles (for example a fake `mt_log.h` or `HOST_TEST` local
definitions that write to stderr). Define `DBG_TAG` at the top of every `.c`
file that logs. `DBG_LVL` sets a per-file compile-time logging ceiling; it may
raise or lower verbosity relative to the Kconfig default
`CONFIG_MT_LOG_DEFAULT_LEVEL`. Set it explicitly only when the file needs a
different ceiling (for example `event_bus.c` raises it to `DBG_DEBUG` when
`CONFIG_EVENT_BUS_TRACE` is enabled):

```c
#define DBG_TAG "app_runtime"
#include "mt_log.h"
```

- [MUST NOT] Define `DBG_TAG` in a header; it would leak between includers.
- [MUST NOT] Use `printf` for logging; `printf` is only for interactive terminal
  tools.
- [MUST NOT] Print heavily from interrupt context or a hot path; timer and hot-path
  logging MUST be rate-limited or lightweight.
- Keep log messages short and diagnostic; log the same error only once, at the
  most appropriate abstraction layer.

## 6. Error Handling and Cleanup

[MUST] A function that must release resources, release locks, roll back state, or
log centrally funnels into a single `exit` label with `goto`, cleaning up in
reverse order of acquisition or state change, so branches neither duplicate nor
miss cleanup:

```c
static esp_err_t _handle_something(void)
{
    esp_err_t err = ESP_OK;
    bool acquired = false;

    err = acquire_resource();
    if (err != ESP_OK)
    {
        LOG_E("acquire resource fail. %#X", err);
        goto exit;
    }
    acquired = true;

    err = do_something();
    if (err != ESP_OK)
    {
        LOG_E("do something fail. %#X", err);
        goto exit;
    }
    /* further operations are checked the same way */

exit:
    if (acquired)
    {
        release_resource();
    }
    return err;
}
```

[MUST] Parameter validation and ordinary failure branches with no cleanup
obligation return directly; do not introduce `goto` for the formality of a single
return point.

Constraints on the unified exit:

- `err` MUST be the error variable of the current function, already holding the
  failure result before the jump.
- The jump target MUST be an `exit` label inside the current function; never jump
  across a variable-length array scope or to another label — on a name clash use a
  local equivalent label or write the `goto` inline.
- Cleanup inside `exit` runs in reverse acquisition order; when cleanup fails,
  keep the first business error unless the interface explicitly requires returning
  the cleanup error.
- A function with a unified exit lets the success path fall through to `exit`; a
  single return point is not a general requirement.
- When the error comes from an expression, assign it to `err` before testing, so
  the expression is not evaluated twice and the logged code matches the test.
- Log errors with business meaning (the operation name plus the error code or
  `esp_err_to_name`), and log the same error only once, at the most appropriate
  abstraction layer; a failure with no logging obligation propagates to the caller
  unchanged.

## 7. Functions

- [SHOULD] A function accomplishes one relatively independent, simple task; keep
  it small and single-purpose. Reconsider splitting when an implementation grows
  long (for split criteria see 2.3).
- [MUST] Validate parameters and state first at public API and trust boundaries:
  external inputs, persisted or network data, hardware state, cross-thread
  shared state, and callbacks invoked by foreign code. A failure with no
  cleanup obligation returns directly (see section 6).
- [SHOULD NOT] Re-check in an internal helper a precondition already enforced by
  the gate that calls it; the helper relies on that invariant, which stays
  enforced at the boundary that owns it. Keep the guard when a caller
  legitimately passes `NULL` or an uninitialized value (for example, no source
  page during the first transition); verify the call contract before removing
  it. Do not add unreachable range clamps, fallback branches for internally
  bounded values, or branches for impossible internal state, and do not
  convert a proven-impossible internal state into a silent success or
  substitute error.

## 8. Formatting and Pre-commit Self-check

### 8.1 AStyle

[MUST] The formatting baseline is AStyle 3.6.19, covering project-owned C/C++
source and header files (`.c`, `.h`, `.cc`, `.cpp`, `.cxx`, `.hh`, `.hpp`,
`.hxx`). The command is idempotent: files that already comply are not rewritten,
so running it performs both formatting and the self-check without a dry run
first:

```sh
astyle --options=none --project=none --style=allman --indent=spaces=4 --indent-preproc-block --pad-oper \
       --pad-header --unpad-paren --suffix=none --align-pointer=name \
       --lineend=linux --convert-tabs \
       <explicit-file-paths>
```

Read-only check (no file changes, for CI or review): append
`--dry-run --error-on-changes`.

Use the installed AStyle if `astyle --version` reports 3.6.19. If unavailable,
build and install that version from upstream:
`cmake -S astyle-3.6.19 -B build -G Ninja && cmake --build build`, producing
`build/AStyle/astyle`. Versions 3.6.15–3.6.18 regress continuation-line
indentation inside `extern "C"` blocks.

[MUST] Exclude build-generated files (such as `main/mmap_generate_*.h`) and
third-party code: ESP-IDF, `managed_components/`, `layers/bsp/XPowersLib/`,
and `sim/third_party/`. Do not
add file-level exclusions or `INDENT-OFF` markers to work around a stable
formatting result.

`mt.py fmt <paths>` accepts repository-relative paths, including files inside
initialized submodules. `mt.py fmt --check` discovers changed C/C++ files in
their owning repositories; raw `git ls-files` in the parent does not.

### 8.2 Pre-commit Flow

Use the commit/acceptance tier in [`doc/verification.md`](verification.md).
Review naming, Doxygen, logging and cleanup exits separately: AStyle does not
check them. State the actual device verification scope for hardware changes.

## 9. Firmware Memory Placement

[SHOULD] Prefer PSRAM for data and task stacks when all callers, callbacks
and drivers can use it safely. Reserve internal SRAM for allocations that
require it. A large pool or an idle task's stack can occupy the contiguous
space a display transfer or audio startup needs later.

| Allocation | Placement and example |
| --- | --- |
| Zero-initialized tables, pools and snapshots | Use `EXT_RAM_BSS_ATTR` with external BSS enabled. Split large payloads from control state that needs internal memory, as in [Connectivity Manager](../layers/middleware/components/connectivity_manager/src/connectivity_manager.c). |
| Runtime buffers | Request `MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT` with `heap_caps_malloc` for byte buffers. Handle allocation failure explicitly. An automatic fallback to internal RAM can exhaust the DMA budget under load. |
| Worker stacks | Check the full call chain for flash operations and cache restrictions. [BLE Stream](../layers/middleware/components/ble_runtime/src/device_stream.c) selects its stack placement at build time. |
| Command queues | Budget item size times queue depth. [Music Service](../layers/middleware/components/music_service/src/music_service.c) uses PSRAM for queues. Connectivity Manager queues pointers to pool entries. |

Pair `xTaskCreatePinnedToCoreWithCaps` with `vTaskDeleteWithCaps` and
`xQueueCreateWithCaps` with `vQueueDeleteWithCaps`. In the owner-managed
pattern used by Music Service, workers signal completion before the owner
reclaims their stacks and queues. Apply the same ownership rules when
initialization fails partway through.

Check the driver's DMA capabilities and alignment requirements for the selected
board. A driver may need an internal staging buffer even when the application
buffer lives in PSRAM. Trace which code, stacks and data must remain
accessible when the cache is disabled. For example,
[music persistence](../layers/middleware/components/music_service/src/music_persistence.c)
runs NVS writes on a short-lived internal stack. The caller keeps the input
alive until the worker finishes.

Reduce peak demand by shortening overlapping lifetimes. The
[startup sequence](../main/app_runtime.c) keeps the display configuration
local to a helper that returns before the SD mount. The
[PCM converter](../layers/middleware/components/music_service/src/music_stream_format.h)
shrinks samples in place because each write stays behind the next unread sample.
Check the effect under [concurrent load](verification.md#internal-sram-and-dma-headroom).
