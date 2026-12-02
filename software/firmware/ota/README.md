# Update PEEP over infrared

Install the OTA loader once over USB. For later releases, plug PEEP into a **BC1.2 dedicated USB charging port** and send the firmware from a XIAO ESP32-C6 with an IR emitter. Back on a computer, PEEP reports its installed release in its USB product name.

## Provision a board

Start at the repository root. You need CMake, Ninja, the Arm GNU bare-metal toolchain, Python 3, and `dfu-util`.

```sh
git submodule update --init --recursive
cd software/firmware
cmake -S . -B build-ota -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake \
  -DCMAKE_BUILD_TYPE=Release -DPEEP_OTA=ON
cmake --build build-ota

private_dir="$HOME/.peep"
mkdir -p -m 700 "$private_dir"
python3 tools/ota.py keygen --output "$private_dir/owner.key"
python3 tools/ota.py factory --key "$private_dir/owner.key" --release 1 \
  --loader build-ota/peep-loader.bin --app build-ota/peep-app.bin \
  --output "$private_dir/peep-factory.bin"
```

Keep the key and factory image private. Both contain the secret that authorizes updates. Back them up together. The XIAO only needs the release package. To replace a lost key, provision the board again over USB.

1. Unplug PEEP. Bridge TP1 (`BOOT0`) to TP2 (`3.3V`), then plug PEEP into a computer. Check that `dfu-util -l` lists `0483:df11`.
2. Run `tools/flash.sh --factory "$private_dir/peep-factory.bin"`.
3. Unplug, remove the bridge while unpowered, and reconnect to the computer. Its USB product name should read `PEEP Keyboard 0x00000001`.

## Set up the IR sender

Use the same [XIAO and emitter wiring](../esp32-trigger/README.md#wiring) as the trigger remote. Connect D1 to the emitter input and connect the XIAO to the computer over a USB data cable. Set the Arduino board to `XIAO_ESP32C6`, enable **USB CDC On Boot**, and upload [esp32-ota.ino](../esp32-ota/esp32-ota.ino). The sender takes firmware over USB serial. Loading the trigger sketch again restores the Wi-Fi remote.

With Arduino CLI and the Espressif 3.3.11 core installed, the equivalent commands are below. Replace the example port with the XIAO port from `arduino-cli board list`.

```sh
port=/dev/cu.usbmodem101
board=esp32:esp32:XIAO_ESP32C6:CDCOnBoot=cdc
arduino-cli compile --fqbn "$board" --build-path build-ota/xiao esp32-ota
arduino-cli upload --fqbn "$board" --port "$port" --build-path build-ota/xiao esp32-ota
```

## Send and confirm a release

From `software/firmware`, rebuild the app and choose a release number higher than the one installed. Packaging and verification use Python’s standard library. Install `pyserial` in the sender’s Python environment with `python3 -m pip install pyserial`.

```sh
private_dir="$HOME/.peep"
cmake --build build-ota
python3 tools/ota.py pack --key "$private_dir/owner.key" --release 2 \
  --app build-ota/peep-app.bin --output build-ota/release-2.peep
python3 tools/ota.py verify --key "$private_dir/owner.key" --package build-ota/release-2.peep
```

1. Plug **PEEP into the dedicated charger** and leave the **XIAO on the computer**. PEEP detects the charger through the USB data pins. Adapters that leave those pins open cannot select maintenance mode.
2. Allow a second for startup. Aim the emitter at the side-facing photodiode with a clear view past the USB receptacle. Close the XIAO serial monitor.
3. Send the package. Allow roughly three minutes per pass for a 10 KiB application, based on the sender’s timing. A second pass can fill in records missed on the first.

   ```sh
   python3 tools/ota.py send --port "$port" --package build-ota/release-2.peep --passes 2
   ```

4. When the sender finishes, allow a few seconds for installation. Move PEEP back to a computer. In the USB device list, look for **`PEEP Keyboard 0x00000002`**. On macOS, use `system_profiler SPUSBDataType`. On Linux, use `lsusb -v -d cafe:5045` and look for `iProduct`.

The XIAO reports what it transmitted. PEEP’s USB product name confirms what it installed. If it still reports the previous release, check the charger, alignment, release number, and key, then resend. After a power loss during reception, resend the complete package. After a power loss during installation, the loader uses the authenticated staged copy to finish on the next boot.

## What fits

PEEP reserves 6 KiB for the loader, 12 KiB each for the installed and incoming applications, and two 1 KiB pages for update records. The linker enforces the application limit. Each release carries the board ID, release number, image length, and a keyed BLAKE2s authenticator. The loader checks the complete staged image before writing the installed copy and authenticates the installed image before starting it. Changing the loader or the owner key uses the wired provisioning procedure above.
