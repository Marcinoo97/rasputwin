# Dual-Booting Windows 11 and Raspberry Pi OS on One NVMe Drive

🏠 **[Overview](../README.md)** · 📖 **[Installation & Setup Guide](INSTALL_GUIDE.md)** · 🖼️ **[Image Showcase](SHOWCASE.md)** · 📊 **[Performance Benchmarks](BENCHMARKS.md)** · ❓ **[FAQ](FAQ.md)** · 🛠️ **[Developer Guide](DEVELOPMENT.md)**

💖 **[Sponsor](https://github.com/sponsors/jay0lee?frequency=one-time&sponsor=jay0lee)** · ☕ **[Ko-fi](https://ko-fi.com/jay0lee)** · 🍓 **[Pi 5 16GB](https://www.amazon.com/RasTech-Raspberry-Pi-16GB-Readers/dp/B0DSP2FVY8?crid=3NII1O2ISZU1B&dib=eyJ2IjoiMSJ9.2HYV3HrA64NwuonC5PSqC0GSiecTK8rO2Rl5g4EO7UobDDGzFWO6Cxua6-WDH9oIvHRLWzAvuPOc22xjMSKwQyM2gHHFFsbjVWvgU82OXn2BPgf1xSsrNE4MKizJMksiVHNLdscVImfQatTAS2xQJwwaJLFPnKRjXqJAYujYcYZIYMPm_67c5AlTv1P1yFAjUpOrgEg4GbVTxkYoRjifcJkYPKaDgbllyAWFkJ7yUc53RVoN_sglNs2kgP3vWFc9_Pgf4NAoJR9bAX4myimUd9v7iIFnWYheZ2pBHAnen_g.g8xTVpa2omX9lBmG71PQQ8u1WL6SUJ9qaXp83M7cywc&dib_tag=se&keywords=raspberry+pi+5+16gb+kit&qid=1798401827&s=electronics&sprefix=raspberry+pi+5+16gb+kit%2Celectronics%2C122&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=5a806601b4d7e3373a722f0a4aeb01a2&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 🔌 **[NVMe HAT](https://www.amazon.com/Geekworm-X1001-Key-M-Peripheral-Raspberry/dp/B0CPPGGDQT?crid=1H40VKUCBF1BP&dib=eyJ2IjoiMSJ9.jrm5BVV8ox0IQwDBQ8IM4ogI56Smrl3bqgHcznPYIunTZ_zNPQro_R3yzNdAEhnBZujDtQZABPD0ZMlR31rgiZ7CeQjEOEoIhgg_mi6dvxjZJrH1r3LXJ-ZdC7OEvfdEIXJD6bZySiXoZaUDYJlFfGM7atzT0k41nOEPI6zW8MiLEKhFcF6g0UjoCsDpe-sZkoQ7P87DKEK-7ljZeKXAc7fwwBXyVOwcEqaX2OOLGzINQM9EdS5tT1HGzB_hBB5cm-_hy4MsJMv5eOczBkWI_1sDtCeIJtx-1k9DoStRvh8.P5qk-cMY9dXosTK_2j48NMHGu1O4_blmOxI4Cycnwiw&dib_tag=se&keywords=raspberry+pi+nvme+hat&qid=1798401899&s=electronics&sprefix=raspberry+pi+nvme+hat%2Celectronics%2C125&sr=1-1&linkCode=ll2&tag=rasputwin-20&linkId=fdb3a6e10201bf86d227e863321eb738&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)** · 💾 **[1TB NVMe](https://www.amazon.com/Samsung-Collectors-Archivists-MZ-V9V1T0B-AM/dp/B0H1NH99GX?crid=3S75EYH1BOIZS&dib=eyJ2IjoiMSJ9.qh6mOaAOZYpLA6RrxzQ_IgXwxrSeB3idX_9L8A9oE-NQHfMNSbCci1oaefTG2mRhuMFx9ZlRPhVZfH2GqvVK61fYr_e7orLNvEvmhcirnEQbstKCw9xEwWxcANKELq32sXGk-I2-HO-kwgJZKINOBXfactfG1Z5oQZiE7Bnoc7D877j0EnJu-SHkSMbrpZEEf8Zv7zfB9Q-MqcUMEuQ_IcP86Th0IRmZpCGjPw2uQGfXxmd0WDIQrYUcbc7VgVv2A5DuI3i9aQcZlDQloqon8z2RoXbOndq5RCDfCDvCHhU.3LSM5ccEt7jeszU25WhqIMrWeY6ccMROBK2z8NceKeY&dib_tag=se&keywords=nvme%2Bssd%2B1tb&qid=1798401936&s=electronics&sprefix=nvme%2Bssd%2B1tb%2Celectronics%2C132&sr=1-3&th=1&linkCode=ll2&tag=rasputwin-20&linkId=cdf7d5091d051403950c823be1e8bcd1&language=en_US&gaOptInStatus=true&ref_=as_li_ss_tl)**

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

---

*As an Amazon Associate I earn from qualifying purchases.*
