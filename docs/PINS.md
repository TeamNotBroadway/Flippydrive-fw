# RP2040 pin use in 1.4.6

These assignments describe what the recovered code programs on the RP2040.
They are inferred from the firmware and have not been checked on a board.
The [main-ODE startup code](../main-ode/main.c) sets the initial functions
and directions. Bus release and reinitialization change several of them.

| GPIO | Main-ODE behavior | Source evidence |
|---|---|---|
| 0–7 | Bidirectional eight-bit disc interface (DI). Two state machines control the direction of four pins each. | [DI setup](../main-ode/di_init.c) and [PIO](../common/di.pio) |
| 12–15 | Four QSPI data lines on PIO1. On its first transmission the sender temporarily uses GPIO 13 as UART0 RX to wait for the ESP readiness byte `e`. | [QSPI driver](../main-ode/qspi.c) and [PIO](../common/qspi.pio) |
| 16 | QSPI clock input | [QSPI PIO](../common/qspi.pio) waits on both levels |
| 17 | Active-low QSPI select input with pull-up | All three QSPI programs wait for a low select |
| 18, 19 | I²C1 SDA and SCL with pull-ups at 400 kHz | [Startup](../main-ode/main.c) and [port expander at 0x20](../main-ode/ioexp.c) |
| 20 | Output, high at rest. The RP2040 drives it low after arming QSPI DMA, waits for GPIO 17 low, then drives it high. | [Transmit, receive and abort](../main-ode/qspi.c) |
| 21 | DI break. On a rising edge the IRQ handler drives it low for 50 ms before releasing it. | [Interrupt handler](../main-ode/drive_irq.c) logs `BRK received` |
| 22 | Audio left/right clock input | [Audio PIO](../main-ode/ai.pio) synchronizes each 32-bit word |
| 23 | SIO output low when the bus is active, input on release. External signal unknown. | [Bus initialization and release](../main-ode/main.c) |
| 24 | Audio bit clock input | [Audio PIO](../main-ode/ai.pio) shifts one bit per cycle |
| 25 | DI host strobe input | [DI PIO](../common/di.pio) and [bypass](../main-ode/bypass.pio) sample command bytes on rising edges |
| 26 | DI reset input with pull-up | [Reset handler](../main-ode/drive_irq.c) stops audio and restarts DI when low |
| 27 | DI direction input | The [DI state machines](../common/di.pio) receive commands when low and reply when high |
| 28 | DI drive strobe. Idle high under SIO, then controlled by the side-set bit on PIO0. | [DI setup](../main-ode/di_init.c) and [helpers](../main-ode/di_internal.h) |
| 29 | Audio data output. Initialized low and switched to PIO1 when streaming starts. | [cmd_audio_stream](../main-ode/audio.c) selects GPIO 29 for the single output bit of `ai_program` |

## Switching functions

The [bootloader updater](../bootloader/esp_port.c) also uses GPIO 16 and
17 as UART0 TX and RX during ESP updates. The [bootloader QSPI driver](../bootloader/qspi.c)
uses the same PIO programs as main-ODE. The [expander](../bootloader/expander.c)
has its own pin numbering, separate from the RP2040 GPIO numbers.

The [source index](BUILD.md#source-index) lists `main` at `0x10080424`,
`di_setup_hardware` at `0x10080cac`, `di_gpio_irq_cb` at `0x200005e4`,
`qspi_tx_data` at `0x20003a04` and `cmd_audio_stream` at `0x20004230` in
main-ODE.
