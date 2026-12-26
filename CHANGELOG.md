# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [2.0.0] - 2026-12-26

Written anew, with `r308_` for every name. The [README](README.md) lists every old
call with its new one, under "Coming from version 1".

### Changed

- **Works bare metal, and with FreeRTOS or ThreadX**, through
  [osal](https://github.com/nimaltd/osal). Version 1 needed FreeRTOS with CMSIS-RTOS v1,
  and two tasks of its own.
- **A handle for each module**, set up by `r308_init()`. Version 1 had one, set in
  `FingerPrintConfig.h`.
- **Every call returns an error that says what happened.** Nobody came, a stranger and a
  module that does not answer were all the same -1 before.
- **Each step goes on as soon as the module has answered.** An enrolment slept a whole
  second for each of its steps, and took 8.5 seconds at the least.
- The time to wait for a finger is an argument, in milliseconds or for ever.
- The power switch and the touch pin are the application's.
- Nothing to call from the UART's interrupt.
- The repository is called fingerprint-r308. It was FingerPrint, and the old address
  leads to it.
- The licence is Apache 2.0.

### Added

- `r308_verify()`, which checks a finger against one id.
- `r308_prompt_cb()`, which tells the person what to do during an enrolment.
- An enrolment stops at a finger that is there already under another id.
- `r308_identify_nb()`, `r308_verify_nb()`, `r308_enroll_nb()` and `r308_process()`, which
  never wait.
- `r308_cancel()` from any thread or interrupt.
- `r308_wake()`, for a module whose power is switched.
- Modules that hold more or fewer than 500 fingers, such as the R307 with 1000.
- Unit tests, with CI on every commit.
- `libnima.yml`, so [libNIMA](https://github.com/nimaltd/libNIMA) can install it.

### Fixed

- **After a bad image, a scan went on to search for whatever the module had in its memory
  from before.** That could be the last finger.
- **Nothing could be stored under the locations 242 to 255 and 497 to 499.** The sum of the
  command was cut to one byte.
- **A bit wrong in the answer to a search gave another person's location.** The sum was not
  checked.
- A wrong length in an answer wrote past the end of a buffer.
- A delete that met another call did nothing, and returned `true`.
- The password check could take an old answer for its own.
- An enrolment was over at the first bad image. Now the person is asked for the touch
  again.

## [1.0.0] - 2018-06-24

The first version.
