# 👆 fingerprint-r308

[![CI](https://github.com/nimaltd/fingerprint-r308/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/fingerprint-r308/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/fingerprint-r308?style=social)](https://github.com/nimaltd/fingerprint-r308)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

The R308 and R307 optical fingerprint modules on a UART, written in C for the STM32 HAL.

It tells whose finger is on the glass, checks a finger against one id, and takes new fingers in, as many as the module holds. The module does the comparing by itself, and the library speaks its protocol: every answer is checked, a finger is waited for as long as you like, and the wait can be ended at any time. It works on any STM32 family, bare metal or with an RTOS.

---

## ✨ What you get

- `r308_identify()`: whose finger is it
- `r308_verify()`: is it the finger of this id
- `r308_enroll()`: a new finger, with two touches, and a callback that tells the person what to do next
- Delete one finger or all of them, and how many there are
- Each of the three touch calls also as a job that returns at once: `r308_identify_nb()`, `r308_verify_nb()` and `r308_enroll_nb()`, with `r308_process()`
- A time to wait for the finger in milliseconds, or for ever, and `r308_cancel()` that ends it from any thread or interrupt
- An error that says what happened: nobody came, a stranger, a bad image, or a module that does not answer
- Every answer checked: its header, its length and its sum
- The number of fingers the module holds is asked from the module, 120 to 1000
- Getting ready again after its power was off
- Nothing to configure, and no HAL callback to write
- As many modules as you have UARTs for
- Small: about 1.6 KB of flash, and 120 bytes of RAM for each module
- Unit tested on every commit

Not in it: moving the fingerprint data itself between the module and the STM32, the module's own password, address, security level and baud rate settings, and DMA.

---

## 📁 Layout

```
src/    r308.h, r308.c, r308_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`r308_version.h` is for code that needs to know the version: `#if R308_VERSION >= R308_VERSION_OF(2, 0, 0)`, or `R308_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

Get it once per machine from [its releases page](https://github.com/nimaltd/libNIMA/releases/latest): the installer for Windows, macOS or Linux, which puts the `libnima` command on your PATH as well.

Then, from the root of your STM32 project:

```bash
libnima nimaltd/fingerprint-r308
```

r308 waits and locks through [osal](https://github.com/nimaltd/osal), so with an RTOS the wait sleeps and other threads run. libNIMA puts osal in first, and asks for its folder like any library. If another library already brought osal into your project, that copy is kept and nothing is asked.

### From a downloaded zip

Downloaded this repository with **Code**, **Download ZIP**? Give libNIMA the zip in place of `nimaltd/fingerprint-r308`, with no need to unpack it:

```bash
libnima D:/Downloads/fingerprint-r308-main.zip
```

Only the files the library needs are copied into your project, and the zip is left alone. An unpacked folder works the same way. On a machine with no internet, give it the osal zip as well, `libnima D:/Downloads/fingerprint-r308-main.zip D:/Downloads/osal-main.zip`, so it does not try to fetch osal. [libNIMA's README](https://github.com/nimaltd/libNIMA#using-it) has every option, and how to install on a machine with no internet at all.

### Updating, and pinning a version

Run the same command again. Every file is replaced, and one you changed is saved to a `.bak` file first. osal is updated only when r308 needs a newer one, and your `osal_config.h` is kept.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/fingerprint-r308 --ref fbd73c8
```

### Or copy the files in by hand

1. Copy `src/r308.h` and `src/r308_version.h` into your project's `Core/Inc`
2. Copy `src/r308.c` into your project's `Core/Src`
3. Copy every header in the `src` folder of [osal](https://github.com/nimaltd/osal) into `Core/Inc`

### Or add the whole repository to a CMake build

If you keep this repository as a submodule rather than installing it:

```cmake
add_subdirectory(osal)     # r308 needs it, and links it for you
add_subdirectory(fingerprint-r308)
target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::r308)
```

`target_link_libraries` has no `PRIVATE` on purpose. CubeMX links your application without one, and CMake refuses to mix the two forms on one target.

The target is INTERFACE, the same kind `libnima` writes: the sources compile as part of your own target, so they find `main.h` and the HAL with your include paths and defines.

---

## 🔌 Wiring and CubeMX

### The module

| Signal | R308 pin | R307 pin | Goes to |
|---|---|---|---|
| Power | 2, Vin | 1 | 4.5 to 6 V, up to 150 mA while it looks at a finger |
| GND | 5 | 2 | GND |
| TXD | 3 | 3 | RX of the UART |
| RXD | 4 | 4 | TX of the UART |
| Touch | 6 | 5 | Any GPIO input, or nothing |
| Touch power | 1, Vt | 6 | R308: 4.2 to 6 V. R307: 3.3 to 5 V. Always on, about 5 microamperes, only for the touch pin |

The numbers and the voltages are from the makers' manuals. Boards and cables differ, so go by what is printed on yours. The power is 5 V and the lines are 3.3 V, so they go straight to the STM32.

The library needs TXD, RXD, power and ground. The other pins are yours, for [saving power](#saving-power).

The commands are from the manuals of the [R308](https://media.jamtronic.com/uploads/2023/03/1a02381f393ee3fa.pdf) and the [R307](https://cdn.hackaday.io/files/1911088176364672/r307-fingerprint-module-user-manual.pdf). Other modules with the same packets, which start with `EF 01`, may work as well, but the library is not written for them.

### In CubeMX

- **The UART**: Mode **Asynchronous**, **57600 Bits/s**, **8 Bits**, parity **None**, stop bits **1**
- **NVIC Settings**: enable the UART's **global interrupt**
- **RX** pin: **Pull-up**, so that a module without power sends nothing
- **DMA Settings**: nothing. At 57600 baud there is a byte every 174 microseconds, and only while an answer comes

There is no HAL callback to write. The UART belongs to the library, and nothing else may send or receive on it, `printf()` included.

---

## 🚀 Getting started

```c
#include "r308.h"

r308_t reader;

int main(void)
{
    uint16_t id;

    /* ... HAL init, MX_GPIO_Init(), MX_USART1_UART_Init() ... */

    if (r308_init(&reader, &huart1) != R308_ERR_NONE)
    {
        Error_Handler();
    }

    while (1)
    {
        /* Up to 10 seconds for a finger. */
        switch (r308_identify(&reader, &id, 10000))
        {
            case R308_ERR_NONE:      open_the_door(id); break;
            case R308_ERR_NO_MATCH:  red_light();       break;
            case R308_ERR_NO_FINGER: break;                     /* Nobody came. */
            default:                 break;                     /* Try again.   */
        }

        HAL_Delay(1000);
    }
}
```

`r308_init()` waits until the module is there, up to a second after power on. A finger that is still on the glass is read again by the next call. That is what the second in the loop is for.

`r308_verify(&reader, id, 10000)` is the same for one id: `R308_ERR_NONE` when it is that finger, `R308_ERR_NO_MATCH` when it is another. Use it after a card or a code has said who it should be.

### A new finger

It takes two touches of the same finger, and it is lifted between them. The library tells you what the person has to do, in a function that you write:

```c
void r308_prompt_cb(r308_t *handle, r308_prompt_t prompt)
{
    switch (prompt)
    {
        case R308_PROMPT_PUT:   lcd_print("Put your finger on");     break;
        case R308_PROMPT_LIFT:  lcd_print("Take it off");            break;
        case R308_PROMPT_AGAIN: lcd_print("Not good. Take it off");  break;
    }
}
```

```c
/* 20 seconds for each touch. */
r308_err_t err = r308_enroll(&reader, id, 20000);

if (err == R308_ERR_NONE)
{
    /* The finger is in the module, under id. */
}
else if (err == R308_ERR_DUPLICATE)
{
    /* It was there already, under another one. */
}
```

- The ids go from 0 up, to 499 in a module that holds 500
- The module keeps the fingers through a power off. Which person an id stands for, and which ids are free, is yours to keep: the modules have no command that tells it
- **An enrolment under an id that has a finger replaces it**
- After `R308_PROMPT_AGAIN` comes another `R308_PROMPT_PUT`, once the finger is gone
- The callback comes from inside `r308_enroll()`. Show something there and return. Of this library, only `r308_cancel()` may be called in it

### Without waiting

`r308_identify()` waits for a person, and that can take long. When your loop has other things to do, start it as a job and ask on every turn:

```c
r308_err_t err = r308_process(&reader);

if (err != R308_ERR_BUSY)
{
    if (err == R308_ERR_NONE)
    {
        open_the_door(id);
    }

    /* The next one. id has to stay where it is, so it is a global or a static one. */
    r308_identify_nb(&reader, &id, HAL_MAX_DELAY);
}
```

- `r308_identify_nb()`, `r308_verify_nb()` and `r308_enroll_nb()` return `R308_ERR_NONE` once the job has begun, or at once what is wrong. `R308_ERR_BUSY` means that another job runs, and nothing happened
- `r308_process()` moves the job on. It returns `R308_ERR_BUSY` while it runs, then how it ended. Asked again, it says the same until the next job
- **Call it often, every few milliseconds.** The module does not say by itself that a finger is there. It has to be asked for one picture after the other, and `r308_process()` is what asks. A loop that comes by every 500 ms asks twice a second, and a quick touch goes unseen
- No answer is lost when it comes late
- The first `R308_PROMPT_PUT` comes from inside `r308_enroll_nb()`, the others from `r308_process()`

### Ending the wait

`r308_cancel()` ends the wait for a finger, from another thread, from `r308_prompt_cb()` or from the interrupt of a button. It returns at once, and the call that waits, or the job, then ends with `R308_ERR_CANCELLED`. When the finger came just before it, the job ends with what the module found.

While a job waits for a finger, `r308_delete()` and the other calls give `R308_ERR_BUSY`. So cancel it, ask `r308_process()` until it is no longer busy, and go on.

### Saving power

The module takes about 40 mA as long as it has power. The touch pin works without it, from the touch power alone. So the least power is a switch in the power line, a transistor on a GPIO pin, and the touch pin on an interrupt that wakes the STM32:

```c
/* A finger is there: the touch pin changed. */
HAL_GPIO_WritePin(R308_POWER_GPIO_Port, R308_POWER_Pin, GPIO_PIN_SET);

if (r308_wake(&reader) == R308_ERR_NONE)
{
    err = r308_identify(&reader, &id, 2000);
}

HAL_GPIO_WritePin(R308_POWER_GPIO_Port, R308_POWER_Pin, GPIO_PIN_RESET);
```

`r308_wake()` waits until the module is ready, about 300 ms after power on, and is needed after every power on that comes later than `r308_init()`. Leave the power off for at least 300 ms before it comes on again. The maker warns that a little current leaks through the lines of the UART into a module whose power is off. The manuals do not say which level the touch pin has with a finger on it. Version 1 of this library took low for a finger, so measure yours.

### With an RTOS

Set `OSAL_RTOS` in your `osal_config.h`:

| Value | For |
|---|---|
| `OSAL_RTOS_NONE` | Bare metal, no RTOS |
| `OSAL_RTOS_CMSIS_V1` | FreeRTOS through CMSIS-RTOS v1, `cmsis_os.h` |
| `OSAL_RTOS_CMSIS_V2` | FreeRTOS through CMSIS-RTOS v2, `cmsis_os2.h` |
| `OSAL_RTOS_THREADX` | ThreadX, `tx_api.h` |

The calls that wait then sleep meanwhile, and other threads run. Any number of threads may call them, and they take turns. So a thread that wants to delete a finger while another waits for one calls `r308_cancel()` first, or it waits as long as the other. A job from an `_nb` call belongs to the thread that started it, which also calls `r308_process()`. While it runs, the others get `R308_ERR_BUSY`.

Start the RTOS first. With one set, call every function but `r308_cancel()` from a thread, `r308_init()` included, and never from `main()` before the kernel starts.

### Several modules

Each has an `r308_t` and a UART of its own. `r308_prompt_cb()` is told which one it is about.

---

## 🧰 API

| Function | What it does |
|---|---|
| `r308_err_t r308_init(r308_t *handle, UART_HandleTypeDef *huart)` | Set up a module, and wait until it is there |
| `r308_err_t r308_wake(r308_t *handle)` | Get ready again after its power came back |
| `r308_err_t r308_identify(r308_t *handle, uint16_t *id, uint32_t timeout_ms)` | Wait for a finger, and find out whose it is |
| `r308_err_t r308_verify(r308_t *handle, uint16_t id, uint32_t timeout_ms)` | Wait for a finger, and check it against one id |
| `r308_err_t r308_enroll(r308_t *handle, uint16_t id, uint32_t timeout_ms)` | Take a new finger in. The time is for each touch |
| `r308_identify_nb(...)`, `r308_verify_nb(...)`, `r308_enroll_nb(...)` | The same as jobs. Return at once |
| `r308_err_t r308_process(r308_t *handle)` | Move the job on, and say how it goes |
| `void r308_cancel(r308_t *handle)` | End the wait for a finger |
| `r308_err_t r308_delete(r308_t *handle, uint16_t id)` | Forget one finger. An id with none is no error |
| `r308_err_t r308_delete_all(r308_t *handle)` | Forget all of them |
| `r308_err_t r308_get_count(r308_t *handle, uint16_t *count)` | How many there are |
| `void r308_prompt_cb(r308_t *handle, r308_prompt_t prompt)` | Yours to write: what the person has to do next |

`HAL_MAX_DELAY` as the time waits for ever. A number that comes back through a pointer changes only when the call returns `R308_ERR_NONE`.

| Error | Means |
|---|---|
| `R308_ERR_NONE` | Done, or started. It is 0 |
| `R308_ERR_INVALID` | `r308_init()` did not work, the UART is not set to 8 bits without parity, or the id is out of range |
| `R308_ERR_BUSY` | A job runs |
| `R308_ERR_UART` | The command did not go out, or something else uses the UART |
| `R308_ERR_TIMEOUT` | The module does not answer |
| `R308_ERR_ANSWER` | A command or an answer with a bit wrong |
| `R308_ERR_MUTEX` | The RTOS could not create the mutex, usually a heap that is too small, or refused it, as from an interrupt |
| `R308_ERR_MODULE` | The module failed, or it has a password of its own |
| `R308_ERR_NO_FINGER` | Nobody touched it in time, or let go of it |
| `R308_ERR_CANCELLED` | `r308_cancel()` ended it |
| `R308_ERR_IMAGE` | The finger was not well on the glass, or too dirty or dry |
| `R308_ERR_NO_MATCH` | Not one of the fingers, or not the one of that id |
| `R308_ERR_DUPLICATE` | The finger is there already, under another id |
| `R308_ERR_MISMATCH` | The two touches do not make one finger |

Only `r308_cancel()` may be called from an interrupt.

Everything in an `r308_t` is the library's own, in its member `priv`. What you ask for comes through the pointer you give.

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. They have a module of their own that keeps to the maker's protocol, a person whose finger comes, stays and goes, a UART, and a clock that moves by the microsecond. Answers come late, cut short or with a wrong bit, the module loses its power, a wait is cancelled at every point there is, and two threads come at once. After each fault the next call has to work. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

One command does everything:

```bash
python test/run_tests.py
```

It configures, builds and runs the suite, then tells you plainly whether it passed. The RTOS is osal's, which has its own tests. Add `--clean` to start from an empty build folder.

If you prefer doing it by hand:

```bash
cmake -S test -B test/build
cmake --build test/build
ctest --test-dir test/build --output-on-failure
```

---

## ⬆️ Coming from version 1

Version 1 is kept as the release [v1.0.0](https://github.com/nimaltd/fingerprint-r308/releases/tag/v1.0.0), for a project that stays on it.

| Was | Is now |
|---|---|
| `FingerPrint.h`, `FingerPrint.c`, `FingerPrintConfig.h`, `FingerPrintUser.c` at the top | `src/r308.h`, `src/r308.c`, and nothing to configure |
| FreeRTOS through CMSIS-RTOS v1 alone, with two tasks of the library's own | Bare metal, FreeRTOS or ThreadX, `OSAL_RTOS` in `osal_config.h`, and no task |
| `_FINGERPRINT_USART` | The UART is given to `r308_init()` |
| `_FINGERPRINT_POWER_PIN`, `_FINGERPRINT_IRQ_PIN` | The pins are yours. [Saving power](#saving-power) has the code for them |
| `FingerPrint_Init(priority)` | `r308_init(&reader, &huart1)` |
| `FingerPrint_RxCallback()` in the UART's interrupt | Gone |
| `Fingerprint_VerifyPassword(0)` | `r308_init()` and `r308_wake()` say if it is there |
| `FingerPrint_Scan()`, -1 for no match and for every error | `r308_identify(&reader, &id, time)`, with an error that says which |
| `FingerPrint_Detect(location)` | What `r308_identify()` returns |
| `Fingerprint_SaveNewFinger(location, seconds)` | `r308_enroll(&reader, id, time)`, in milliseconds |
| `FingerPrint_ReadTemplateNumber()` | `r308_get_count(&reader, &count)` |
| `FingerPrint_DeleteByLocation(location)`, `FingerPrint_DeleteAll()` | `r308_delete(&reader, id)`, `r308_delete_all(&reader)` |
| `FingerPrint_DeleteByFinger(seconds)` | `r308_identify()`, then `r308_delete()` with the id it found |
| `true` when it worked | `R308_ERR_NONE`, which is 0. So check for it by name |

The fingers in the module stay, under the same numbers.

The [changelog](CHANGELOG.md) lists what is fixed.

---

## 🛠️ Troubleshooting

**`R308_ERR_TIMEOUT` from `r308_init()`.** The module hears nothing, or cannot be heard. In this order: TXD to RX and RXD to TX, 5 V on its power pin that holds while the module starts, the baud rate, which is 57600 unless somebody changed it, and the ground.

**`R308_ERR_UART`.** The UART's global interrupt is off in CubeMX, or something else in the program uses the same UART.

**`R308_ERR_INVALID` from `r308_init()`.** It comes before `MX_USART1_UART_Init()`, or the UART is not set to 8 bits and parity None.

**`R308_ERR_INVALID` from every other call.** `r308_init()` did not work. After an error it may be called again.

**`R308_ERR_MODULE` from `r308_init()`.** Somebody gave the module a password. The library has no call for that.

**The same finger opens the door again and again.** It is still on the glass. Wait for a second, or until the touch pin says that it is gone.

**A touch goes unseen.** With the `_nb` calls, `r308_process()` comes too rarely. See [Without waiting](#without-waiting).

**`R308_ERR_IMAGE` with some people.** A dry finger, or only its tip. Clean the glass, and let them press a little harder with the flat of the finger. Taking a second finger in under another id helps those with worn ones.

---

## 🤝 Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for the style rules and how to run the tests. Nothing to sign, just open a pull request.

---

## 💖 Support

I write these libraries in my own time and give them away, because good tools should be easy to get. If this one saved you an afternoon, there are two things that genuinely help:

**⭐ Star the repo.** It costs you one click, it helps other engineers find the library, and it is the main reason I keep going.

**☕ [Buy me a coffee on Ko-fi](https://ko-fi.com/nimaltd).** Any amount is a real motivation to keep writing, documenting and maintaining this work.

[![GitHub](https://img.shields.io/badge/GitHub-Follow-black?style=for-the-badge&logo=github)](https://github.com/NimaLTD)
[![YouTube](https://img.shields.io/badge/YouTube-Subscribe-red?style=for-the-badge&logo=youtube)](https://youtube.com/@nimaltd)
[![Instagram](https://img.shields.io/badge/Instagram-Follow-purple?style=for-the-badge&logo=instagram)](https://instagram.com/github.nimaltd)
[![LinkedIn](https://img.shields.io/badge/LinkedIn-Connect-blue?style=for-the-badge&logo=linkedin)](https://linkedin.com/in/nimaltd)
[![Email](https://img.shields.io/badge/Email-Contact-red?style=for-the-badge&logo=gmail)](mailto:nima.askari@gmail.com)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-orange?style=for-the-badge&logo=ko-fi)](https://ko-fi.com/nimaltd)

---

## 📜 License

Apache License 2.0. See [LICENSE.md](LICENSE.md).

You are free to use this in commercial and closed source products. What the license asks in return is that you keep the copyright notice and pass along the [NOTICE](NOTICE) file, so the credit travels with the code.

The test folder vendors [Unity](https://github.com/ThrowTheSwitch/Unity) under its own MIT license, kept in [test/unity/LICENSE.txt](test/unity/LICENSE.txt). It is only used for testing and is not part of what you flash to a device.
