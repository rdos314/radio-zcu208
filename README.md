# ZCU208 RFSoC Radio Firmware & Linux System

This repository contains the Vivado FPGA hardware design, Vitis 2025.1 Cortex-R5 real-time control firmware, and PetaLinux (System Device Tree) configuration for the AMD/Xilinx ZCU208 RFSoC platform.

## Repository Structure

```text
├── vivado/           # Vivado FPGA project, Block Design, RTL, and XDC constraints
├── vitis/            # Vitis 2025.1 platform, R5 control firmware, test utilities, and boot.bif
├── linux/            # PetaLinux project configuration, device tree, and rootfs (SQLite)
├── analyze/          # Linux analysis app
├── server/           # Windows server that receives the records from the Linux app
├── pcb/              # PCBs needed for the analyzer
├── sim/              # RF filter analysis qith QUCS
├── pic/              # Microcontroller firmware for the monitor PCB
├── rel/              # Local staging directory for build deliverables & GitHub Release assets (git-ignored)
├── sysroot/          # Extracted ARM64 target sysroot for Windows CLion cross-compilation (git-ignored)
├── get_vivado.sh     # Copies Vivado bitstream (.bit) and hardware handoff (.xsa) into rel/
├── get_vitis.sh      # Copies Vitis ELFs into rel/ and packages rel/BOOT.BIN via bootgen
├── build_linux.sh    # Updates PetaLinux from Vitis SDT, builds Linux images, and stages them in rel/
├── build_sysroot.sh  # Builds PetaLinux SDK and archives a Windows-safe sysroot-YYYY-MM-DD.tar.gz
├── copy_boot.sh      # Copies BOOT.BIN and Linux boot files from rel/ to a mounted SD card BOOT partition
└── create_sd.sh      # Partitions and formats a new SD card (FAT32 BOOT + Ext4 rootfs)
└── upload_release.sh # Upload rel/ as a GitHub release
└── upload_sysroot.sh # Upload sysroot as a GitHub release
```

## PetaLinux install
Ubuntu 22.04.5 must be used to build PetaLinux. Link: https://releases.ubuntu.com/jammy/<br><br>

Create a user "ubuntu" since full paths are used in the source.

Install the required software modules before installing PetaLinux:<br>
sudo apt-get install iproute2 gawk python3 python build-essential gcc git make net-tools libncurses5-dev tftpd zlib1g-dev libssl-dev flex bison libselinux1 gnupg wget git-core diffstat chrpath socat xterm autoconf libtool tar unzip texinfo<br><br>

The PetaLinux installer can be downloaded here: https://www.xilinx.com/support/download/index.html/content/xilinx/en/downloadNav/embedded-design-tools.html<br>
Download the "PetaLinux installer" and the "ZCU208 BSP" to /home/ubuntu<br><br>

Install PetaLinux like this:<br>
chmod 755 ./petalinux-v2025.1-final-installer.run<br>
./petalinux-v2025.1-final-installer.run --dir /home/ubuntu/petalinux --platform "arm aarch64"<br>

## Embedded Vitis install

Embedded Vitis and Vivado can be installed either on Windows or on Linux. Link: https://www.xilinx.com/support/download/index.html/content/xilinx/en/downloadNav/vitis.html<br><br>

For Linux, download and install to /home/user/xilinx and then install the libs like this:<br>
cd /home/user/xilinx/2025.1/Vitis/scripts<br>
sudo ./installLibs.sh<br><br>

## Build & Staging Workflow

All build stages exchange binaries through the git-ignored `rel/` directory. You can either build every stage from source or download prebuilt release artifacts into `rel/` to rebuild only a single component (such as the R5 firmware).

### 1. Vivado Hardware Build
1. Open `vivado/adc.xpr` in Vivado.
2. Run **Synthesis**, **Implementation** (`impl_1`), and **Generate Bitstream** (`ps_wrapper.bit`).
3. Export hardware via **File -> Export -> Export Hardware...** (with **Include bitstream** checked) to `vivado/ps_wrapper.xsa`.
4. Stage the hardware deliverables into `rel/`:
   ```bash
   ./get_vivado.sh
   ```

### 2. Vitis 2025.1 Platform & R5 Firmware
1. Open `vitis/` as your workspace in Vitis 2025.1.
2. Open `platform/vitis-comp.json`, select **Switch XSA**, and point it to `rel/ps_wrapper.xsa` (this regenerates the System Device Tree under `vitis/platform/hw/sdt/`).
3. Build the `platform` component, the R5 `control` application, and any test utilities.

### 3. PetaLinux Build (from Vitis SDT)
Run the root build script on Ubuntu to synchronize PetaLinux with `vitis/platform/hw/sdt/`, compile the kernel/rootfs/U-Boot/DTB, and stage `bl31.elf`, `u-boot.elf`, `system.dtb`, and `image.ub` into `rel/`:
```bash
./build_linux.sh
```
*(Optional: Set `PETALINUX_SETTINGS=/path/to/settings.sh` if PetaLinux is installed in a custom path.)*

### 4. Package `BOOT.BIN`
Run the Vitis staging script to copy `zynqmp_fsbl.elf`, `zynqmp_pmufw.elf`, and `control.elf` into `rel/` and generate `rel/BOOT.BIN` using `vitis/boot.bif`:
```bash
./get_vitis.sh
```

## SD Card Deployment

* **Quick boot update (existing SD card):**
  ```bash
  ./copy_boot.sh /media/\$USER/BOOT
  ```
* **Full SD card provisioning (new SD card):**
  ```bash
  sudo ./create_sd.sh /dev/sdX
  ```

* **Root filesystem update (existing SD card):** needed when the apps or kernel modules have changed, as `copy_boot.sh` only updates the BOOT partition. With the card in the Ubuntu computer:
  ```bash
  sudo tar -xzf linux/images/linux/rootfs.tar.gz -C /media/$USER/rootfs && sync
  ```

## Linux app (analyze)

`analyze/` is built into the root filesystem by `build_linux.sh` and is started at boot by systemd. What it does with the data is set with **Linux out** in the menu of the front panel: `Ignore` (default), `Stdout` or `TCP`. Use **Save** to keep it after a restart. When the line is selected, the last row of the LCD shows if the app is running, and with `TCP` if the server is connected.

Standard output of the service goes to the journal:
```bash
journalctl -u analyze -f
```

Only one copy can run at a time. Stop the service before running or debugging the app from CLion:
```bash
sudo systemctl stop analyze
```

### Server on the PC (TCP)

Open `server/` as a project in CLion and build it with the MinGW toolchain. Start it on the PC, and select `TCP` on the front panel:
```
server               Shows a summary once per second
server -p            Writes the records as text
server -w data.bin   Also saves the records in a file
server -r data.bin   Writes a saved file as text
```

The server announces itself on the local network and the board connects to it, so no addresses are needed. Allow the server on private networks when the Windows firewall asks. The board connects to TCP port 5208 on the PC, and the announcements use UDP port 5208. If the board is on another network, put the address of the PC in `/etc/default/analyze` on the board, and restart the service:
```bash
echo ANALYZE_SERVER=192.168.1.10 | sudo tee /etc/default/analyze
sudo systemctl restart analyze
```

The data is not encrypted, and the board connects to any server that announces itself, so only use it on a trusted network. The format is described in `analyze/record.h`.

The R5 and the app communicate through a mailbox in the second half of the configuration BRAM, see `vitis/control/src/mailbox.h`. The app maps it with `/dev/axidma`.

## GitHub Releases & Windows CLion Cross-Compilation

Large binary artifacts and the cross-compilation sysroot are excluded from Git and distributed via date-stamped **GitHub Releases**:

1. **Firmware & Hardware Releases (`fw-YYYY-MM-DD`):** Upload the contents of `rel/` (`BOOT.BIN`, `image.ub`, `ps_wrapper.bit`, `ps_wrapper.xsa`, `system.dtb`, `boot.scr`).
2. **Sysroot SDK Releases (`sysroot-YYYY-MM-DD`):** Generate a Windows-compatible archive (with dereferenced symlinks) on Ubuntu:
   ```bash
   ./build_sysroot.sh
   ```
   Upload `sysroot.tar.gz` to a GitHub Release, download it on Windows, and extract it into `sysroot/` for CLion cross-compilation.

## Antennas and preamplifiers

Isolator: https://www.herostechnology.co.uk/pages/RF_Galvanic_Isolators.html                            3 MHz - 2.5 GHz<br>
LNA: https://www.pasternack.com/1.5-db-1.3-ghz-low-noise-amplifier-35-db-gain-sma-pe15a1054-p.aspx      10MHz - 1.3GHz, 35dB, 1.5 NF<br>
LNA: https://www.pasternack.com/1.7-db-550-mhz-low-noise-amplifier-29.7-db-gain-sma-pe15a1044-p.aspx    10MHz - 550 MHz, 30dB, 1.7 NF<br><br>

## Example design

doc: https://docs.amd.com/r/en-US/ug1309-rf-data-converter-interface<br>
source: https://account.amd.com/en/forms/downloads/design-license-xef.html?filename=RF_Analyzer_2024_2.zip<br><br>

doc: https://www.xilinx.com/publications/products/board-kits/zcu208-dds-ila-2020p2.pdf<br>
source: https://account.amd.com/en/forms/downloads/design-license-xef.html?filename=ZCU208_dds_ila_2020p2.zip<br>

## Important links
https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/zcu208.html<br>
https://xilinx-wiki.atlassian.net/wiki/spaces/A/pages/18841823/Booting+via+Serial+ATA+SATA+on+ZCU102+Evaluation+Platform<br>
https://adaptivesupport.amd.com/s/article/000037805?language=en_US<br>
https://xilinx-wiki.atlassian.net/wiki/spaces/A/pages/18842475/PetaLinux+Yocto+Tips#PetaLinuxYoctoTips-HowtoAutoRunApplicationatStartup<br>
https://docs.amd.com/r/en-US/Vitis-Tutorials-Embedded-Software<br>
https://docs.amd.com/r/en-US/ug1209-embedded-design-tutorial/Tutorial-Design-Files<br>
https://numato.com/kb/styx-partitioning-sd-card-for-petalinux/<br>
https://adaptivesupport.amd.com/s/article/1192842?language=en_US<br>
https://github.com/Xilinx/embeddedsw/blob/master/XilinxProcessorIPLib/drivers/rfdc/examples/xrfdc_mts_example.c<br>
https://docs.amd.com/r/en-US/pg269-rf-data-converter/MTS-Sequencing<br>
https://docs.amd.com/r/en-US/ug835-vivado-tcl-commands/<br>
https://github.com/Xilinx/embeddedsw/tree/master/XilinxProcessorIPLib/drivers/board_common/src/rfclk<br>
https://layers.openembedded.org/layerindex/branch/master/layers/<br>
https://www.analog.com/en/products/adl5569.html<br>
https://ez.analog.com/rf/f/q-a/115814/adl5569-single-ended-input<br>



