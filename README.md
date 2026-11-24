
# HW4 — Smart Temperature Monitoring and Alarm System

Arduino Uno R3 project demonstrating **SPI**, **Timer1 compare-match interrupts**, **external interrupts**, **EEPROM persistence**, and concurrent nonblocking application tasks. Designed for Wokwi with one MAX7219 8×8 matrix and an analog NTC module; a compile-time switch supports a physical LM35.

## Hardware and wiring

| Device | Arduino Uno R3 |
|---|---|
| MAX7219 DIN / CS / CLK | D11 (MOSI) / D10 (SS) / D13 (SCK) |
| MAX7219 V+ / GND | 5V / GND |
| Analog NTC S / + / - | A0 / 5V / GND |
| Button 1 (mode) | D2 to GND, `INPUT_PULLUP` |
| Button 2 (threshold) | D3 to GND, `INPUT_PULLUP` |
| Green LED | D4 -> 220 ohm -> LED anode; cathode -> GND |
| Red LED | D5 -> 220 ohm -> LED anode; cathode -> GND |
| Buzzer (+ / -) | D8 / GND (Wokwi buzzer) |

The two button connections must be on **different internal switch contact groups**. Common GND is required. The MAX7219 module already contains its driver electronics. Confirm that the real buzzer can be driven directly from an I/O pin; otherwise use a transistor driver. Do not connect a DC motor or relay directly to an Arduino pin.

### Circuit diagram

![Arduino Uno temperature monitoring circuit](electric-circuit-simulation.PNG)

## Build and run

1. Create a Wokwi Arduino Uno project and wire the parts as above.
2. Paste `sketch.ino` into the editor. The project uses Arduino core `SPI`, `EEPROM`, AVR headers and `math.h`; no third-party library is required.
3. Set `#define SENSOR_LM35 0` for Wokwi's analog NTC sensor. Run the simulation at 16 MHz (standard Uno).
4. Open Serial Monitor at **9600 baud**. Change the NTC sensor's temperature slider.
5. Press **D2** to toggle between scrolling temperature (integer degrees C) and an eight-row temperature bar (0–40 C). Press **D3** to cycle alarm thresholds 20, 25, 30, 35, 40 C.
6. Above the selected threshold, the red LED and repeating buzzer turn on; otherwise the green LED is on. An invalid ADC reading is treated as an alarm.
7. Change the threshold, stop and restart the simulation, and check the printed `Restored limit` value. **Persistence across Wokwi simulation restarts is simulator-dependent**; verify power-cycle retention on a physical Uno.

## Physical LM35 variant

Set `#define SENSOR_LM35 1`. Replace the NTC module with an LM35: with the **flat face toward you and legs downward**, typical TO-92 pin order is left = Vs (5V), middle = Vout (A0), right = GND. **Verify the actual part's datasheet and orientation before wiring.**

The LM35 conversion is:

`temperatureC = ADC * (5.0 / 1023.0) * 100.0`

It assumes an accurate 5 V ADC reference. The physical LM35 does not natively reproduce the Wokwi NTC model or its negative-temperature range with a single 5 V supply.

## Software architecture

- **Timer1 CTC ISR** increments a 32-bit millisecond tick (`OCR1A=249`, prescaler 64, 16 MHz clock); the main loop reads it atomically.
- **INT0 / INT1 ISRs** only set volatile button-event flags. The loop confirms the active-low pin state and applies a 180 ms debounce window.
- **SPI** sends MAX7219 register/data pairs at 1 MHz, mode 0, MSB first. One 8×8 display scrolls compact 3×5 digits and `C`, or shows a bar graph.
- **ADC** samples every 500 ms. Wokwi NTC uses beta = 3950 K, 10 kohm at 25 C and a 10 kohm divider. LM35 uses its separate linear conversion.
- **EEPROM** byte 0 is a magic marker (`0xA7`); byte 1 is the threshold (20–40 C in 5 C increments). `EEPROM.update()` minimizes unnecessary writes. EEPROM is never accessed in an ISR.
- **Cooperative tasks**: matrix every 120 ms, sensor every 500 ms, status print every 1000 ms, alarm buzzer on for 160 ms per 1000 ms. No `delay()` in `loop()`.

## Timer1 configuration

The Arduino Uno uses a 16 MHz clock.

Timer1 is configured in Clear Timer on Compare Match (CTC) mode with a prescaler of 64 and `OCR1A = 249`.

The interrupt frequency is calculated as:

`f = 16,000,000 / (64 * (249 + 1)) = 1000 Hz`

Therefore, the interrupt period is:

`T = 1 ms`

The Timer1 interrupt updates the system time counter. Periodic application tasks are executed in the main loop rather than inside the ISR.

## EEPROM memory layout

| Address | Type | Description |
|---|---|---|
| 0 | `uint8_t` | Initialization marker (`0xA7`) |
| 1 | `uint8_t` | Saved alarm threshold (20–40 °C) |

The threshold changes in increments of 5 °C.

`EEPROM.update()` is used to avoid unnecessary writes when the stored value has not changed.

The saved threshold is loaded during startup. Persistence after a physical power cycle must be verified on an Arduino Uno.

## Test plan and acceptance criteria

| Test | Expected outcome |
|---|---|
| Boot | Serial prints `HW4 ready` and restored threshold |
| NTC temperature slider: -24 °C | Serial near -24 °C (previous isolated test: -24.1 °C) |
| D2 press | Matrix toggles between text and bar |
| D3 press | Limit advances by 5 °C and is saved |
| Temperature crosses threshold | Red LED and periodic buzzer on; green LED off |
| Temperature drops below threshold | Green LED on; red LED and buzzer off |
| Reset / power cycle | Threshold restored **on hardware** |
| Concurrent behavior | Serial, display and button actions continue during alarm |

### Observed Wokwi test results

| Test | Result |
|---|---|
| Program compilation and startup | PASS |
| Temperature measurement | PASS |
| Alarm activation | PASS |
| Normal operating state | PASS |
| Alarm threshold adjustment | PASS |
| MAX7219 display | Partially verified; full mode-switching test pending |
| EEPROM power-cycle persistence | Not yet verified |
| Timer1 timing accuracy | Not yet measured |
| Physical LM35 accuracy | Not yet tested |

The individual NTC sensor, buttons, LEDs and buzzer were also tested successfully.

These results were obtained in the Wokwi simulation environment and do not establish real-hardware accuracy.

## Limitations and troubleshooting

- The 8×8 matrix cannot show a full multi-character number simultaneously at a readable size; the text scrolls. The bar graph clamps values below 0 °C and above 40 °C.
- NTC and LM35 are different sensors; calibration and accuracy cannot be inferred from Wokwi alone. NTC assumptions depend on the simulated module's divider orientation and beta coefficient.
- The threshold changes on each valid press; a very brief press can be missed if released before the main loop checks the pin. The debounce method is intentionally simple.
- On the Uno, `tone()` uses Timer2; Timer1 is reserved for the project scheduler. Avoid other libraries that reconfigure Timer1.
- If LED polarity is reversed, the LED will not illuminate. If buttons appear permanently pressed, check the switch's internally connected pins.
- For physical buzzer drive, check current rating; use a transistor if necessary.
