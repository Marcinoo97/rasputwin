===========================================================================
  RasPutWin Optional Driver: Install Windows 11 to USB Thumb / microSD
===========================================================================

DISCLAIMER:
We do NOT recommend installing Windows 11 onto USB thumb drives or microSD
cards. Consumer flash media has very poor random write performance and wears
out rapidly under a full Windows OS. For a fast, reliable installation on
Raspberry Pi 5, use a PCIe NVMe SSD (NVMe HAT) or a USB-attached SSD.

If you still want to install Windows 11 onto removable USB thumb or microSD
media using standard Windows Setup (bypassing VDS error 0x8004255A /
VDS_E_DISK_REMOVEABLE), load this optional filter driver manually:

HOW TO USE IN WINDOWS SETUP:
1. Boot the RasPutWin Windows 11 installer on your Raspberry Pi 5.
2. When Windows Setup reaches the disk selection screen ("Select location
   to install Windows 11"), click "Load driver" -> "Browse".
3. Navigate to this folder on the WIN11_SETUP USB partition:
      \RasPutWin\Optional\UsbThumbInstall\
4. Select "RasPutWin Removable-to-Fixed Disk Filter (Optional USB/SD Install)"
   and click Next.
5. Windows Setup will reload the disk stack with removable drives presented
   as fixed disks. Select your target drive/partition and install normally.

Note: This driver is intentionally NOT pre-installed into the default image.
It is only loaded if you explicitly select it during Windows Setup.
