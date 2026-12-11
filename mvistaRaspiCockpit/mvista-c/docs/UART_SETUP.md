# Raspberry Pi 5 UART setup (GPIO14 TXD / GPIO15 RXD) - not yet verified on the target Pi

1. Enable UART0 on the 40-pin header (Raspberry Pi OS Bookworm; file is `/boot/firmware/config.txt`):
   ```
   dtparam=uart0=on        # Pi 5: UART0 on GPIO14/15   (alternative spelling: dtoverlay=uart0-pi5)
   ```
2. Disable the serial login console but keep the UART hardware:
   `sudo raspi-config nonint do_serial_hw 0` (hardware on) and `sudo raspi-config nonint do_serial_cons 1` (console off);
   make sure `console=serial0,115200` / `console=ttyAMA0,...` is gone from `/boot/firmware/cmdline.txt`.
   `sudo systemctl disable --now serial-getty@ttyAMA0.service`
3. `sudo usermod -aG dialout $USER`, then reboot.
4. **Verify the device - do not assume `/dev/serial0`.** On a Pi 5 `serial0` may point at the separate 3-pin debug UART (`ttyAMA10`).
   ```
   ls -l /dev/serial* /dev/ttyAMA*
   pinctrl get 14-15            # expect TXD0 / RXD0 alt function on GPIO14/15
   dmesg | grep -i -E "ttyAMA|uart"
   ```
   The software default is `/dev/ttyAMA0`; use `--port` or `MVISTA_UART_PORT` if your mapping differs.
5. Make sure nothing else owns the port: `sudo fuser -v /dev/ttyAMA0` (must print nothing), `systemctl list-units | grep -i getty`.
   The driver opens the port exclusively and reports `link_open_failed` otherwise.
6. `sudo apt install -y python3-serial`
7. Loop-back check before connecting the STM32: join GPIO14 and GPIO15 and run
   `python3 -c "import serial;s=serial.Serial('/dev/ttyAMA0',921600,timeout=1);s.write(b'x'*100);print(len(s.read(100)))"` -> `100`.
