# Hardware inventory and pin map

Board: RT-Thread RT-Spark, STM32F407ZGT6, 168 MHz, 1 MB flash, 128 KB SRAM + 64 KB CCM.
"Lab 4" = checked on this board with the Lab 4 firmware. The results with this firmware are in
[verification.md](verification.md). The console command `inventory` prints the present state of each module.

## 1. Inventory

| Module | Group | Bus and pins | Use in ShelfGuard | Evidence and limits |
|---|---|---|---|---|
| AHT10/AHT2x | sensor | software I2C3, 0x38, SCL PE0, SDA PE1 | temperature, humidity | Lab 4: works. Near the warm board parts, so not exact room air |
| AP3216C | sensor | software I2C2, 0x1E, SCL PF1, SDA PF0 | light = door, proximity = hand | Lab 4: works. Proximity has no unit of distance; a dark door opening at night is not seen |
| ICM20608 | sensor | software I2C2, 0x68 or 0x69 | movement, tilt | Lab 4: works. No interrupt line is used, 50 Hz polling |
| 4 keys | input | PC5 UP, PC1 DOWN, PC0 LEFT, PC4 RIGHT, active low | local control | all 4 work (24 Dec 2026) |
| 19 RGB LEDs, WS2812B | indicator | PA7 (TIM3_CH2 + DMA), enable PF2 | main indicator | Lab 4: works. The board cannot see its own light |
| Red and blue LED | indicator | PF12, PF11, active low | alarm, network | 24 Dec 2026: red seen during a sensor fault; the network LED is green on this board (photo), going off without Wi-Fi not confirmed by eye |
| Buzzer | indicator | PB0 (TIM8_CH2N, 20 kHz PWM) | remote and local signal | heard at 15 % (24 Dec 2026), not at 1 % and 5 %. Volume limited to 15 % |
| LCD ST7789, 240x240 | indicator | FSMC bank 1 NE3, D/C PD13, reset PD3, light PF9 | not used; console command `lcd` | stayed white in Lab 2 and Lab 4 with two drivers. Reason not proven |
| IR receiver, transmitter | input, communication | PF8, PB1 (38 kHz, TIM1_CH3N) | only the test `ir <hex>` | own frame received (24 Dec 2026) |
| RW007 Wi-Fi | communication | SPI2, CS PF10 | MQTT | Lab 4 code joins a WPA2 network and gets an address. 2.4 GHz only. MQTT works with this firmware (24 Dec 2026) |
| ST-LINK console | communication | USART1, 115200 8N1 | commands, evidence | Lab 4: works |
| W25Q64 SPI flash, 8 MB | storage | SPI2, CS PB12 | boot counter, limits, event buffer | Lab 4: works. Shares SPI2 with Wi-Fi |
| microSD slot | storage | SDIO, PC8-PC12, PD2 | only the test `sd` | no card was available: not tested |
| RTC | time | internal, LSE 32.768 kHz, PC14/PC15 | time after a reset | Lab 4: works. No coin cell: the time is lost without power |
| ES8388 audio codec | sensor (microphone) | I2C2 0x10, I2S | not used: sound recording is not needed and is private | `inventory` checks only its address |

## 2. Buses

| Bus | Pins | Devices | Protection |
|---|---|---|---|
| I2C2 (software) | PF1 SCL, PF0 SDA | ICM20608, AP3216C, ES8388 | one mutex |
| I2C3 (software) | PE0 SCL, PE1 SDA | AHT | one mutex |
| SPI2 | PB13 SCK, PC2 MISO, PC3 MOSI | RW007 (PF10), W25Q64 (PB12) | one mutex, DMA |
| TIM3 + DMA1 stream 5 | PA7 | RGB matrix | control task only |

Sources: RT-Thread board support package `stm32f407-rt-spark`, `sdk-bsp-stm32f407-spark` (pins only), and tests in Lab 3 and
Lab 4. The file `firmware/App/Inc/board_pins.h` names the source of each pin.

## 3. Flash memory map (W25Q64)

| Area | Use |
|---|---|
| start to 8 MB - 392 KB | not used, not changed |
| next 8 KB | 2 sectors: limits and boot counter, written in turn |
| next 128 KB | ring of 32 sectors for events, 32 bytes each |
| last 256 KB | Lab 4 log, not changed |
