# Dual-Booting Windows 11 and Raspberry Pi OS on One NVMe Drive

🏠 **[Overview](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 🖼️ **[Image Showcase](SHOWCASE.md)** · 📊 **[Performance Benchmarks](BENCHMARKS.md)** · ❓ **[FAQ](FAQ.md)** · 🛠️ **[Developer Guide](DEVELOPMENT.md)** · 💖 **[Sponsor](SPONSOR.md)**

This guide explains how to install Raspberry Pi OS onto free space on the same NVMe SSD as Windows 11 without wiping the drive or overwriting Windows.

> [!IMPORTANT]
> **Back up your data first.** Editing partition tables carries a risk of data loss. Do **not** use Raspberry Pi Imager directly on your NVMe SSD — Imager overwrites the entire drive, including Windows 11.

If you want the simplest dual-boot setup with zero partition surgery, keep Raspberry Pi OS on a separate microSD card or USB drive and install Windows 11 on the NVMe SSD instead.

---

## Prerequisites

- Windows 11 installed on your NVMe SSD (via the [Installation & Setup Guide](INSTALL_GUIDE.md)) with **unallocated space** left for Raspberry Pi OS — at least 16 GB, or 32 GB+ recommended. You can either leave unallocated space during Windows Setup or shrink the Windows partition later in **Disk Management**.
- A temporary microSD card running **Raspberry Pi OS** so you can partition the NVMe drive and copy files onto it safely offline.
- A downloaded Raspberry Pi OS 64-bit `.img.xz` image from [raspberrypi.com/software/operating-systems](https://www.raspberrypi.com/software/operating-systems/).

---

## Step 1 — Boot Raspberry Pi OS from microSD and Inspect the NVMe Drive

1. Power off the Pi 5, insert your temporary Raspberry Pi OS microSD card, and boot into Raspberry Pi OS.
2. Open a terminal and inspect your NVMe GPT layout:
   ```bash
   sudo parted /dev/nvme0n1 print
   ```
   You will typically see four Windows partitions — EFI System Partition, MSR, Windows NTFS, and Recovery — followed by free space at the end of the disk.

---

## Step 2 — Create the Raspberry Pi OS Partitions

Create two new partitions inside the unallocated space at the end of `/dev/nvme0n1`:

- A **512 MB FAT32** boot partition for Raspberry Pi OS firmware and kernel files
- An **ext4** root partition using the remaining free space

You can do this visually with GParted — installed via `sudo apt update && sudo apt install -y gparted` — or from the terminal using `parted`. Note the exact start offset of your free space from `parted /dev/nvme0n1 print free`, then format the two newly created partitions. Replace `p5` and `p6` below with the actual partition numbers created on your drive:

```bash
sudo mkfs.vfat -F 32 -n bootfs /dev/nvme0n1p5
sudo mkfs.ext4 -L rootfs /dev/nvme0n1p6
```

> [!CAUTION]
> Double-check the partition numbers with `lsblk -f /dev/nvme0n1` before running `mkfs`. Never format the Windows EFI System Partition or Windows NTFS partition.

---

## Step 3 — Extract and Copy the Raspberry Pi OS Image to Your New Partitions

Instead of flashing the image onto the whole disk, decompress the `.img.xz` file, attach it as a loopback device, and copy each partition's contents with `rsync`:

```bash
unxz 202*-raspios-*-arm64*.img.xz
IMG=$(ls 202*-raspios-*-arm64*.img | head -n 1)

LOOP=$(sudo losetup --show -fP "$IMG")
sudo mkdir -p /mnt/img-boot /mnt/img-root /mnt/nvme-boot /mnt/nvme-root

sudo mount "${LOOP}p1" /mnt/img-boot
sudo mount "${LOOP}p2" /mnt/img-root
sudo mount /dev/nvme0n1p5 /mnt/nvme-boot
sudo mount /dev/nvme0n1p6 /mnt/nvme-root

sudo rsync -aAXv /mnt/img-boot/ /mnt/nvme-boot/
sudo rsync -aAXv /mnt/img-root/ /mnt/nvme-root/
```

---

## Step 4 — Update `cmdline.txt` and `/etc/fstab` with Your New Partition UUIDs

Because the copied image still points to its original partition IDs, update both files to match your new NVMe partitions.

1. Print the `PARTUUID` values for your new FAT32 and ext4 partitions:
   ```bash
   sudo blkid /dev/nvme0n1p5 /dev/nvme0n1p6
   ```
2. Edit `/mnt/nvme-boot/cmdline.txt`:
   ```bash
   sudo nano /mnt/nvme-boot/cmdline.txt
   ```
   Replace the `root=PARTUUID=...` value with the `PARTUUID` of `/dev/nvme0n1p6`. Also remove any `init=/usr/lib/raspberrypi-sys-mods/firstboot` resizing script if present, since the partition is already sized to your chosen space.
3. Edit `/mnt/nvme-root/etc/fstab`:
   ```bash
   sudo nano /mnt/nvme-root/etc/fstab
   ```
   Update the `/boot/firmware` line to use the `PARTUUID` of `/dev/nvme0n1p5`, and update the `/` line to use the `PARTUUID` of `/dev/nvme0n1p6`.

---

## Step 5 — Unmount Cleanly

```bash
sudo sync
sudo umount /mnt/img-boot /mnt/img-root /mnt/nvme-boot /mnt/nvme-root
sudo losetup -d "$LOOP"
```

---

## Step 6 — Switching Between Windows 11 and Raspberry Pi OS

On a single NVMe drive, the Pi 5's SPI bootloader starts from whichever FAT partition is configured in the EEPROM `PARTITION` setting — by default partition 1, which is the Windows EFI System Partition holding `RPI_EFI.fd`.

- **Booting Windows 11:** The default NVMe boot path loads `RPI_EFI.fd` from partition 1 and starts Windows 11 automatically.
- **Booting Raspberry Pi OS on the same NVMe:** You can switch the Pi 5 bootloader's target partition with `sudo rpi-eeprom-config --edit` by setting `PARTITION=5` — replacing `5` with your Raspberry Pi OS FAT32 boot partition number — or test a one-time boot to partition 5 from Linux using `sudo reboot 5`. To return to Windows 11, reboot without a partition argument or set `PARTITION=1`.

For more details on how the Pi 5 bootloader selects partitions and boot devices, see Raspberry Pi's official [Bootloader Configuration documentation](https://www.raspberrypi.com/documentation/computers/raspberry_pi.html#raspberry-pi-bootloader-configuration) and our [Frequently Asked Questions](FAQ.md#can-i-dual-boot-windows-11-and-raspberry-pi-os).
