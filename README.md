# DroneSim

Firmware that turns one Waveshare ESP32-C5-Touch-LCD-2.8 into a bench source of drone-like test signals, for checking that a drone detector detects what it should. You choose a signal on the touch screen, or a test program chooses it over USB, and you watch what the detector beside it does.

**This firmware transmits.** It starts idle and sends only when asked, for 1 to 120 s at a time. Read [Before you send anything](#before-you-send-anything).

| It sends | How |
| --- | --- |
| Remote ID (ASTM F3411 / ASD-STAN) | Wi-Fi beacon, Wi-Fi NAN, Bluetooth 4 legacy, Bluetooth 5 extended and coded advertising |
| The French electronic identification | Wi-Fi beacon |
| A stand-in for an aircraft's own Wi-Fi link | A named network and data frames both ways between two made-up addresses |
| Analog FPV video on 5.8 GHz (experimental) | A still picture as a frequency-modulated carrier with 625-line sync, from the chip's own radio, with no other part |

It does not send control links (ExpressLRS and the like), digital video, or any maker's own drone identification.

## Status, 1 Dec 2026

- This repository builds with ESP-IDF 5.5.1. **The build from this repository has not been flashed or run.** Its code is that of a test rig in another Retia project, firmware 0.3.2, with the names changed; every measurement below was taken there.
- The Remote ID and Wi-Fi link modes start, run and end by their clock, by the firmware's own report. **No receiver has confirmed them from this firmware.**
- The analog video is received as a steady picture by a second ESP32-C5 board running an analog video receiver, a hand's width away: see [What is measured](#what-is-measured).
- Whether any drone detector detects any of it is not measured.
- The output power of the analog video is **not known**.

## What you need

- A Waveshare ESP32-C5-Touch-LCD-2.8 (ESP32-C5, 2.8 inch touch screen, USB-C) with its antenna.
- ESP-IDF 5.5.1.
- Python 3 with pyserial for `tools/dronesim.py`. ESP-IDF's own Python has it.
- For the video's picture and check only: ffmpeg, an analog 5.8 GHz video receiver, and a USB video grabber on its output.

## Build and flash

```sh
. ~/esp/esp-idf/export.sh
cd firmware
IDF_COMPONENT_MANAGER=0 idf.py set-target esp32c5
IDF_COMPONENT_MANAGER=0 idf.py build
idf.py -p PORT flash
python -m esptool --chip esp32c5 -p PORT --before default_reset --after watchdog_reset --no-stub read_mac
```

The last line restarts the board through its watchdog. The restart that `idf.py flash` ends with restarts the processor and not the radio, and on this chip a board whose radio was left running by hand can then hang in its boot ROM (seen on the receiver board, not on this firmware). The same line gets a board out of that state.

The screen then shows `DRONESIM`, a green `IDLE`, eight rows, three settings and `STOP`.

## Use it by hand

The screen is upright, 240 by 320, USB-C at the foot.

1. Put the board beside the detector under test.
2. Press the three settings at the foot until they say what you want: the Wi-Fi channel (6 or 36), `LOW` or `HIGH` power, and the time (10, 20, 60 or 120 s).
3. Press a row. The state line turns red and counts down.
4. It stops by itself at the end of the time. To stop sooner, press `STOP` or the row again.

| Row | Mode on USB | On the air |
| --- | --- | --- |
| RID Wi-Fi beacon | `wifi_beacon` | Remote ID message pack in a beacon's vendor element |
| RID Wi-Fi NAN | `wifi_nan` | The same in a NAN action frame |
| RID BLE legacy | `ble_legacy` | A 31-byte advertisement with the Basic ID |
| RID BLE extended | `ble_extended` | Message pack in an extended advertisement, 1M PHY |
| RID BLE coded | `ble_coded` | The same on the coded PHY |
| French ID | `french` | The French identification element |
| Wi-Fi link (lab) | `wifi_link_lab` | A network named `DJI-C5-LAB-TEST` and data frames both ways, 50 a second |
| Analog video 5.8 | `video_analog` | See [Analog video](#analog-video-on-58-ghz) |

The channel is for the Wi-Fi rows; the video row takes only the time. While the video is sent the screen stands still, and a finger anywhere on the glass ends it.

What the Remote ID modes say, always: serial number `C5-LAB-TEST-0001`, description `LAB TEST - SYNTHETIC`, no position, from a locally administered address. Wi-Fi goes out at 6 Mbps on channel 6 or 36, five frames a second, at 2 or 10 dBm requested; Bluetooth every 100 ms at -12 or 0 dBm requested. These are settings asked of the driver, not measured powers. Country code DE.

## Use it from a computer

```sh
DS="python3 tools/dronesim.py --port /dev/cu.usbmodemXXXX"      # or --serial with the board's USB serial number
$DS status                                   # what it is doing, as JSON
$DS on wifi_beacon --for 20 --channel 6      # returns when the run is over; exit code 0 if it ended as planned
$DS on ble_coded --for 30 --power high --log /tmp/dronesim.log
$DS on video_analog --for 60 --mhz 5800
$DS off                                      # stop whatever runs
$DS tap 120 60                               # as a finger at x 120, y 60
$DS video-bench                              # the video's timing with nothing sent
```

- `on` tells the board to stop on every way out: the end of the time, an error, Ctrl-C, a kill. The board ends each run by its own clock as well.
- `--log` appends each ON and OFF with the computer's time.
- There is no default port, and a board that does not say it is DroneSim is refused.
- Only one program can hold the port.

On the wire it is one JSON object a line at any baud rate (USB serial):

```json
{"cmd":"start","mode":"wifi_beacon","channel":36,"duration_s":25,"wifi_dbm":2,"ble_dbm":-12}
{"cmd":"start","mode":"video_analog","duration_s":60,"mhz":5800,"dev_khz":4000}
{"cmd":"stop"}
{"cmd":"status"}
{"cmd":"tap","x":120,"y":60}
{"cmd":"video_bench","fields":50}
{"cmd":"boot"}
```

The board answers with events (`boot_idle`, `started`, `stopped`, `timeout_stopped`, `options`, `tx_status` every 2 s, `command_rejected`, `tx_error`). Every line carries the whole state, among it `mode`, `remaining_ms`, `started_by` (`usb` or `touch`), the settings on the screen, `video_end` (why the last video run ended: `time`, `stop` or `touch`) and the video's timing figures. Limits: time 1 to 120 s, channel 6 or 36, Wi-Fi 2 or 10 dBm, Bluetooth -12 or 0 dBm, video 5740 to 5860 MHz in steps of 20, swing 2000 to 8000 kHz.

## Analog video on 5.8 GHz

What a 5.8 GHz FPV camera link sends is a carrier whose frequency follows the picture. DroneSim makes one from the ESP32-C5's own radio: the vendor's test tone switches the transmit chain on at a frequency, and the processor then writes each sample into the register that feeds the transmit DAC. That way to the DAC was found by the [esp32-sdr-trx](https://github.com/jochenhammes/esp32-sdr-trx) project and its [ESP32-C5 port](https://github.com/sjunger/esp32-sdr-trx), which use it for voice. It is not a documented use of the chip.

| | |
| --- | --- |
| Picture | One still picture, 240 by 144 points in grey. Built in: a test card that says `DRONESIM` and `SYNTHETIC VIDEO  LAB USE` |
| Signal | 625 lines of 64 us in two interlaced fields, with equalising and broad pulses, as a camera sends. Sync tip lowest frequency, white highest |
| Frequency | 5740 to 5860 MHz in steps of 20 (FPV band F, channels 1 to 7). Default 5800 MHz |
| Swing | Sync tip to white 4 MHz by default, centred on the frequency |
| Samples | 8.0 million a second (measured): the processor writes every one |
| Power | Not known |

Your own picture:

```sh
python3 tools/picture.py image.jpg --centre 0.5    # then build and flash again
python3 tools/video_check.py --device 2            # a frame from a receiver's USB grabber, compared with the picture
```

`tools/picture.py` writes `firmware/main/picture_local.h`, which the build takes in place of the test card and which git leaves out.

What to know about it:

- **A still picture, not a film.** The processor is busy with every sample, so nothing can be loaded while a picture is sent.
- **It is not a clean camera signal.** At 8 million samples a second each level also appears 8 MHz away, 14 dB below it at the default swing (measured by the receiver). A detector that looks at the shape of the spectrum sees those copies. A wider swing brings them closer and stronger.
- While it sends, only `stop` and `status` are answered, and a `stop` may take 160 ms. The Wi-Fi driver is stopped for the run and started after it.

## What is measured

On 1 Dec 2026, on the test rig this code comes from (firmware 0.3.2), against a second ESP32-C5-Touch-LCD-2.8 running a receive-only analog video receiver, a hand's width away, the receiver 2 MHz above the transmitter and its gain set by its own tool. Five runs of 100 s:

| Transmitter on | Line lock lost | Field syncs taken / passed over | Late lines counted by the transmitter | Decoded picture against the one sent |
| --- | --- | --- | --- | --- |
| 5800 MHz | 0 | 2887 / 0 | 0 | 0.987 |
| 5800 MHz | 0 | 2901 / 0 | 0 | 0.986 |
| 5800 MHz | 0 | 2963 / 0 | 0 | 0.987 |
| 5840 MHz | 19 | 2850 / 5 | 0 | 0.986 |
| 5860 MHz | 11 | 2953 / 10 | 0 | 0.986 |

In all of them the receiver measured the line at 63.999 to 64.000 us, 3 to 6 ns of jitter between line starts, a line sync pulse of 4.47 us (4.7 intended), and nothing below black. The last column is a correlation of the two pictures at 240 by 144 points.

Also measured there, by the firmware's own report: each of the seven Wi-Fi and Bluetooth modes started, ran 12 s and ended at its time with no error; Wi-Fi and Bluetooth modes still work after video runs.

## Not measured

- This repository's build on a board.
- Any Remote ID or Wi-Fi link mode at a receiver.
- Whether a drone detector detects any mode.
- The analog video on a spectrum analyser, a monitor or goggles. Its power, and any distance but a hand's width.
- What makes the spells of lost line lock in some runs (the 11 and 19 above; earlier runs had more).
- Starting and ending the video from the screen.

## Before you send anything

- **You are responsible for what you transmit.** Use it on a bench, beside the detector, for as short as the test needs. Know the rules for 2.4 GHz, 5 GHz Wi-Fi channels and 5725 to 5875 MHz where you are; the analog video's power is not known, so do not assume it is within any limit.
- **Remote ID is a safety system.** What this sends is marked as a test: one made-up identity, no position, a locally administered address. Do not change it to look like a real aircraft, and do not use it where someone could take it for one. Sending false Remote ID is against the law in many places.
- The 80 MHz Wi-Fi channel 149 to 161 covers 5735 to 5815 MHz: the video on 5800 MHz is inside it.
- A detector hears this board. Do not send while somebody else is measuring or calibrating a detector on the same desk.
- When a run ends badly (`OFF NOT CONFIRMED`, `tx_error`, `ready` false), unplug the board.

## When it does not work

| What you see | Likely cause |
| --- | --- |
| `dronesim.py`: "this is not a DroneSim board" | The port is another board. Check the serial number |
| `dronesim.py`: "no answer" | Another program holds the port, or the board is not flashed |
| `command_rejected` | A value outside the limits above |
| The state line says `RADIO FAULT` | The radio did not start, or did not come back after a video run. Unplug and plug in again; `status` gives `error_operation` |
| The header says `NO TOUCH` | The touch chip did not answer. USB still works |
| Only `ESP-ROM ... rst:0x7` on the port, again and again | The board hangs in its boot ROM: the esptool line under [Build and flash](#build-and-flash) |

## Layout and licences

```text
firmware/                 the ESP-IDF project
  main/tx.c               Wi-Fi and Bluetooth modes
  main/test_frames.c      what the Remote ID and Wi-Fi link modes send
  main/video.c            the analog video
  main/screen.c, panel.c  the touch screen
  main/main.c             USB commands and the loop
  components/opendroneid  the Remote ID encoder (opendroneid-core-c)
tools/dronesim.py         drive a board over USB
tools/picture.py          any image as the video's picture
tools/video_check.py      compare a grabbed frame with the picture
```

Parts are Apache-2.0 and OFL-1.1, and the parts written for this project have no licence chosen yet: [NOTICE](NOTICE) says which is which and where each comes from.
