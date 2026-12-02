# PEEP

A 12.06 × 8 mm infrared-triggered USB keyboard.

How small can a useful USB automation device get? PEEP is my attempt to find out.

<p>
<img src="docs/media/peep-on-fingertip.jpg" alt="An assembled PEEP board on a fingertip" width="300">
<img src="docs/media/peep-in-usb-a.jpg" alt="PEEP inside a USB-A port" width="300">
</p>

<!-- Add a demo thumbnail and video link here. -->

## Hardware

- Four-layer, 0.8 mm PCB with a direct USB-A edge connection
- STM32F042G6 Cortex-M0 with crystal-less USB Full Speed
- VEMD10940F photodiode and VSOP38338 38 kHz IR receiver
- Factory USB DFU bootloader; bridge BOOT0 to 3.3 V for recovery

## Software

On a computer, PEEP runs the stored keyboard macro when it recognizes the remote’s trigger. It re-arms after playback and 250 ms of quiet.

PEEP can also **update its firmware over infrared**. Install the loader once over USB, then plug PEEP into a dedicated USB charger and aim the XIAO ESP32-C6 sender at the receiver. PEEP authenticates the entire update before installing it. [IR update instructions](software/firmware/ota/README.md)

- [Firmware, build, and flashing instructions](software/firmware/README.md)
- [XIAO ESP32-C6 Wi-Fi / IR remote](software/firmware/esp32-trigger/README.md)
- [KiCad project](PCB/peep/peep.kicad_pro) and [PCB setup](PCB/README.md)
- [BOM and production files](PCB/peep/production/)

The firmware builds and passes native tests.

Use PEEP only on systems you own or have permission to test.

[MIT license](LICENSE). Dependencies retain their own licenses.

