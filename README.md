# DStv 4S (STxH205) UART Exploitation Console

ESP32-based web UART bridge for exploring a DStv 4S decoder (STxH205, PBL 2013.2.2) via its on-board UART test points. The goal is to obtain a shell on the decoder's Linux system so it can be repurposed as a general-purpose Linux box.

**Status: WORK IN PROGRESS.** Shell access has not been achieved yet — the commonly documented backdoors (FIFO injection via `native_helper`, boot interrupt, UART break) did not yield a prompt. This repo documents the tooling built so far.

> Use this only on hardware you own. Modifying your decoder may void the warranty and violate the provider's terms of service.

## What's inside

| Path | Description |
|---|---|
| `src/main.cpp` | ESP32 firmware: web console + UART bridge with boot interrupt, hardware break, baud switching, macros, SSE live output |
| `platformio.ini` | PlatformIO project config (espressif32, Arduino framework) |
| `exploit.py` | Python exploitation menu (shell probe, boot interrupt, FIFO injection, network pivot, macros) |
| `exploit.ps1` | PowerShell quick-command tool |
| `exploit_cmd.bat` | CMD wrapper for sending single commands |
| `payload.sh` | Post-exploitation payload (network bring-up, telnetd, persistence, info dump) — for use once a shell is obtained |

## Hardware

- ESP32 dev board
- DStv 4S decoder with exposed test points

### Wiring

| ESP32 pin | Test point | Direction |
|---|---|---|
| GND | TP_RGND | common ground |
| GPIO16 | TP_TXD | decoder TX -> ESP32 RX |
| GPIO17 | TP_RX_D | decoder RX <- ESP32 TX |

> Do NOT connect TP_RPOWER.

## Build & flash (firmware)

Requires [PlatformIO](https://platformio.org/):

```sh
pio run -t upload
pio device monitor
```

## Configuration

Edit the WiFi credentials at the top of `src/main.cpp`:

```cpp
const char* ssid = "YOUR_SSID";
const char* password = "YOUR_PASSWORD";
```

If the ESP32 can't join your WiFi, it falls back to AP mode (`DStv-Console` / `dstv1234`).

## Usage

1. Flash the firmware and wire the ESP32 to the decoder test points.
2. Open `http://<esp32-ip>/` in a browser (defaults to `192.168.100.21` in the scripts).
3. The console streams all decoder UART output live via SSE.

### Web console features

- **Boot Interrupt** — rapid Ctrl+C sequence during power-up (power cycle the decoder afterwards)
- **HW BREAK** — pulls TX LOW for 200 ms (true UART break)
- **PBL Probe** — cycles baud rates (115200 -> 9600) and sends debug characters
- **Baud switching** — 4800 to 115200
- **Macros** — PBL interrupt, break signal, root shell probe, network setup, system dump, FIFO injection
- Log download and auto-scroll

### Host-side scripts

Python (needs `requests`):

```sh
pip install requests
python exploit.py [esp32-ip]
```

PowerShell / CMD:

```powershell
./exploit.ps1            # interactive menu
.\exploit_cmd.bat "id"   # single command
```

## HTTP API

| Endpoint | Method | Description |
|---|---|---|
| `/` | GET | Web console |
| `/stream` | GET | SSE stream of decoder output |
| `/cmd` | POST | Send raw bytes to decoder UART (body = data) |
| `/macro?name=<name>` | GET | Run named macro (`pbl_interrupt`, `break_signal`, `root_shell`, `network_setup`, `dump_system`, `fifo_inject`, `pbl_probe`, `hard_break`) |
| `/bootint?active=1\|0` | GET | Enable/disable boot interrupt |
| `/hardbreak` | GET | Send hardware break |
| `/pblprobe` | GET | Run PBL debug probe |
| `/baud?rate=<rate>` | GET | Change UART baud rate |

## Known results so far

- No UART prompt (`PBL>` / `STB>` / shell) observed from boot interrupt, hardware break, or baud probes.
- FIFO injection via `/tmp/myfifoRequest` did not execute commands.
- Boot loader is PBL 2013.2.2; previously documented debug/backdoor paths appear to be closed.

## Roadmap

- [ ] Find a working shell entry point (UART, JTAG, or firmware image analysis)
- [ ] Dump and analyze the firmware (`/proc/mtd` partition layout)
- [ ] Network bring-up and telnetd once shell is available

## Disclaimer

This project is for security research and hardware repurposing on devices you own. Do not use it to bypass subscription protections or against equipment that isn't yours.