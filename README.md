# STM32 · Computer Systems Design

Lab work for **Computer Systems Design** (*Načrtovanje računalniških sistemov*), FERI Maribor, 3rd year.
Firmware for the **STM32F3 Discovery** board (STM32F303VC), written in C on top of the STM32Cube HAL,
built with `make` + `arm-none-eabi-gcc` and debugged from VS Code.

| Folder | What it does |
|---|---|
| `vaja0-blink` | First board bring-up: clock setup and LED blinking |
| `vaja1` | GPIO: LEDs and the user button, patterns driven from code |
| `vaja1-defense` | Variants solved live at the lab defense (`zag_pari`, `zag_tri`) |
| `vaja2` | USB CDC virtual COM port: commands from the PC, replies from the board, Python test client (`cdc_n1_test.py`) |
| `vaja3` | Hardware timers and interrupts, verified with a logic analyzer: Saleae `.sal` captures and a [measurement report](vaja3/casovnik_N1_meritve.pdf) in Slovenian (source in `porocilo_izvor/`) |
| `vaja3-defense` | `vaja3` prepared for the lab defense: timings and LED settings are constants at the top of `main.c`, and each button event has its own function. To build it, copy `main.c` over `vaja3/Core/Src/main.c` |
| `vaja4` | Reading on-board sensors and streaming them over USB, with a Python viewer (`senzorji_n1_prikaz.py`) |
| `vscode-template` | VS Code build / flash / debug setup reused by every lab |

## Build

Each lab is an STM32CubeMX project. The vendor `Drivers/` and `Middlewares/` folders are not committed:
open the lab's `.ioc` in STM32CubeMX and press **Generate Code**, then

```bash
cd vaja2
make -j
```

Flash `build/*.elf` with ST-LINK (e.g. `st-flash` or the VS Code launch configuration).
