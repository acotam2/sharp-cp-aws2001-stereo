# Inside the speaker

From the serial console of one pair, December 2026. *Inferred* means it is a conclusion and not something the speaker says.

| Part | Finding | Seen in |
| --- | --- | --- |
| Board | MTV19062, version V01 | U-Boot: `hw_rev=MTV19062_V01 1.0` |
| Chip | MStar, now MediaTek. Internal names C4L, MVX3, MSB25xx, colorado. The exact part number is unknown | Kernel log: `Version : MVX3C4L#...`, `pinctrl-mstar-colorado` |
| CPU | 2 × Cortex-A53 at 1 GHz | `AArch64 Processor [410fd034]`, `CPU:1GHz` |
| Second processor | Cortex-M4 that gets its own firmware, `fwCM4pack.bin`. For voice processing (inferred) | Kernel log |
| Memory | 128 MB, about 107 MB for Linux. U-Boot reports 64 MiB, which is only its own setting | `DRAM size:128MB` |
| Flash | 128 MiB SPI NAND, 2 KiB pages with 128 spare bytes, 128 KiB blocks. ID `2c 14`, which matches Micron MT29F1G01ABAFD | `MID =2c, DID =14` |
| Amplifier | ESMT AD82584F with its own equaliser and limiter, on I²C bus 2 at 0x30, sound over I²S | `AD82584F_GUI_v2.6` in its tuning file |
| Radio | MediaTek MT7663, Wi-Fi 2.4 and 5 GHz and Bluetooth, on an internal USB port | `Chip ID = 0x7663` |
| USB | One host port that can be reached from outside: micro-USB, marked SERV | A stick appears as `/dev/block/sda1` |
| Clock | The clock chip fails to start, so time begins in 1970 | `Failed to initialize rtc hardware` |
| Microphones | None on the board. The software has settings for four, left over from another product | Looked at the board |

## Button and light

- **PAIR** is the only button the kernel names: `pair key(1) registed`. It arrives as an ordinary input event.
- **The light** is on three PWM channels: `/sys/class/pwm/pwmchip0/pwm13` red, `pwm14` green, `pwm15` blue. Writing `5000` to `duty_cycle` is on, `0` is off. All mixtures work.
- **GPIO 12** resets the radio. **GPIO 28** tells the model at start-up: 0 is the CP-AWS0101 subwoofer, 1 the CP-AWS2001. The same firmware runs on both.

## Amplifier

| What | How |
| --- | --- |
| Volume | ALSA control `I2S0 Master Volume`, which ends up in register `0x03`. The Bluetooth player sets it to the phone's volume (0 to 127) plus 119 |
| Mute | Register `0x02`: `0x7f` is muted, `0x00` is not. The stock software mutes it whenever nothing is connected |
| Tuning | `/system/etc/Bt_eq_param.txt`, loaded when a phone connects. 15 filters per channel and a limiter, as hexadecimal coefficients |

Until that file has been loaded, the limiter isn't set. So load it before playing anything loud: see [FIRMWARE.md](FIRMWARE.md#sound).

One value in the stock file looks like a mistake. For channel 2, filter 2, coefficient A1 repeats the value above it. Taken literally it is a bass boost of about 69 dB. The TV tuning file has a sensible value in the same place. It may never be heard, because each speaker has one driver. This project doesn't change it.

## Serial console

The serial port is inside, so the speaker has to be opened. Unplug it first. Pry off the fabric grille, then undo the 6 Phillips screws.

115200 baud, 8N1, no flow control. The kernel log, a U-Boot prompt and a root shell without a password are all there. Press Enter repeatedly while you switch the power on to stop at U-Boot (`MTK #`).
