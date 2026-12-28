/*
 * Copyright (c) 2024, Mario Bălănică <mariobalanica02@gmail.com>
 * Copyright (c) 2026, RasPutWin Contributors
 *
 * RasPutWin EL3 TrustZone Services for Raspberry Pi 5:
 *   1. Firmware TPM 2.0 (fTPM 2.0) CRB over ARM SMC (StartMethod = 11)
 *      backed by Microsoft ms-tpm-20-ref + wolfCrypt + BCM2712 RNG200/OTP,
 *      with A/B encrypted & HMAC-authenticated SPI NOR NV persistence.
 *   2. UEFI Variable NVRAM persistent SPI NOR flash service
 *      (2 MB SPI flash region [0x1D0000, 0x1FA000), zero OTP fuses burned).
 *   3. ACPI PCCT / CPPC Hardware CPU Frequency Scaling (600 - 2400 MHz)
 *      via BCM2712 MIP0 Group 0 Secure FIQ Doorbell + VPU Property Mailbox.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdint.h>
#include <string.h>

#include <arch_helpers.h>
#include <bl31/interrupt_mgmt.h>
#include <common/debug.h>
#include <common/runtime_svc.h>
#include <lib/mmio.h>
#include <lib/spinlock.h>
#include <plat/common/platform.h>
#include <platform_def.h>
#include <rpi_hw.h>
#include <rpi_shared.h>
#include <smccc_helpers.h>

/* External entrypoints from libftpm_el3.a */
extern void rpi5_ftpm_init(uint64_t board_seed);
extern void rpi5_ftpm_exec(uint8_t locality, uint8_t *cmd_buf, uint32_t cmd_len,
			   uint32_t max_resp_len, uint32_t *out_resp_len);
extern int  rpi5_ftpm_is_nv_dirty(void);
extern void rpi5_ftpm_clear_nv_dirty(void);
extern void rpi5_ftpm_digest_nv(uint8_t out_sha256[32]);
extern int  rpi5_ftpm_seal_nv(uint64_t board_serial, uint64_t seq, uint8_t out_slot[20480]);
extern int  rpi5_ftpm_verify_slot(uint64_t board_serial, const uint8_t in_slot[20480], uint64_t *out_seq);
extern int  rpi5_ftpm_unseal_and_load(uint64_t board_serial, const uint8_t in_slot[20480]);
extern void rpi5_ftpm_factory_reset(uint64_t board_seed);

/* Shared Memory Windows (64 KB at 0x00210000..0x0021FFFF, mapped MT_NON_CACHEABLE) */
#define RPI5_TPM2_CRB_BASE		ULL(0x00210000)
#define RPI5_TPM2_LOG_BASE		ULL(0x00211000)
#define RPI5_PCCT_SHM_BASE		ULL(0x00219000)
#define RPI5_MBOX_DMA_BASE		ULL(0x0021A000) /* 8 KB: 0x0021A000..0x0021BFFF */
#define RPI5_NVRAM_STAGE_BASE		ULL(0x0021C000) /* 4 KB: 0x0021C000..0x0021CFFF */
#define RPI5_FTPM_NV_SIZE		U(16384)
#define RPI5_FTPM_SLOT_SIZE		U(20480)        /* 4 KB hdr + 16 KB AES-CTR payload */

/* Safe Reserved SPI NOR Flash Layout inside 2 MB chip (0x000000..0x200000) */
#define RPI5_SPI_UEFI_BASE		U(0x001D0000)
#define RPI5_SPI_UEFI_SIZE		U(0x00020000) /* 128 KB (32 x 4 KB LBAs) */
#define RPI5_SPI_UEFI_BLOCKS		U(32)
#define RPI5_SPI_SECTOR_SIZE		U(4096)
#define RPI5_SPI_PAGE_SIZE		U(256)
#define RPI5_SPI_FTPM_SLOT_A		U(0x001F0000) /* 20 KB (5 x 4 KB) */
#define RPI5_SPI_FTPM_SLOT_B		U(0x001F5000) /* 20 KB (5 x 4 KB) */
#define RPI5_SPI_ALLOWED_BASE		U(0x001D0000)
#define RPI5_SPI_ALLOWED_END		U(0x001FA000) /* Guard + AB journals at 0x1FA000..0x200000 untouched */

/* Minimum required Raspberry Pi 5 SPI EEPROM build timestamp: 2026-12-02 00:00:00 UTC */
#define RPI5_MIN_EEPROM_EPOCH		U(1796176000)

/* SPI NVRAM gate error codes reported to UEFI / Windows launcher */
#define RPI5_NVRAM_ERR_NONE		U(0)
#define RPI5_NVRAM_ERR_OLD_EEPROM	U(1)
#define RPI5_NVRAM_ERR_SPI_GPIO		U(2)
#define RPI5_NVRAM_ERR_SPI_IO		U(3)

/* BCM2712 VPU Mailbox constants */
#define MBOX_READ_OFF			U(0x00)
#define MBOX_STATUS_OFF			U(0x18)
#define MBOX_WRITE_OFF			U(0x20)
#define MBOX_STATUS_FULL		(1U << 31)
#define MBOX_STATUS_EMPTY		(1U << 30)
#define MBOX_CHAN_PROP			U(8)
#define MBOX_DMA_BUS_OFFSET		U(0xC0000000)

#define MBOX_TAG_GET_FW_REVISION	U(0x00000001)
#define MBOX_TAG_GET_BOARD_SERIAL	U(0x00010004)
#define MBOX_TAG_GET_CLOCK_RATE		U(0x00030002)
#define MBOX_TAG_GET_MAX_CLOCK_RATE	U(0x00030004)
#define MBOX_TAG_SET_CLOCK_RATE		U(0x00038002)
#define MBOX_TAG_GET_SPI_EEPROM		U(0x0003009E)
#define MBOX_TAG_SET_SPI_EEPROM		U(0x0003809E)
#define MBOX_CLOCK_ID_ARM		U(3)

#define SPI_CMD_READ			U(0)
#define SPI_CMD_ERASE			U(1)
#define SPI_CMD_WRITE			U(2)

/* BCM2712 MIP0 MSI Doorbell (vector 63 -> SPI 191 -> GIC INTID 223) */
#define BCM2712_MIP0_BASE		ULL(0x1000130000)
#define MIP_INT_RAISE			U(0x00)
#define MIP_INT_CLEAR			U(0x10)
#define MIP_INT_CFGH_HOST		U(0x30)
#define MIP_INT_MASKH_HOST		U(0x50)
#define MIP_INT_MASKL_VPU		U(0x60)
#define MIP_INT_MASKH_VPU		U(0x70)
#define MIP_CPPC_VECTOR			U(63)
#define MIP_CPPC_GIC_INTID		U(223)

/* ARM SiP SMC Function IDs */
#define RPI5_SMC32_TPM2_START		U(0x82000001)
#define RPI5_SMC64_TPM2_START		U(0xC2000001)
#define RPI5_SMC32_FTPM_SAVE_NV		U(0x82000003)
#define RPI5_SMC32_FTPM_LOCK_NV		U(0x82000004)

#define RPI5_SMC32_NVRAM_GET_INFO	U(0x82000010)
#define RPI5_SMC32_NVRAM_LOAD_4K	U(0x82000011)
#define RPI5_SMC64_NVRAM_GET_STAGE32	U(0xC2000012)
#define RPI5_SMC64_NVRAM_SET_STAGE24	U(0xC2000013)
#define RPI5_SMC32_NVRAM_WRITE_PAGES	U(0x82000014)
#define RPI5_SMC32_NVRAM_ERASE_4K	U(0x82000015)
#define RPI5_SMC32_NVRAM_FACTORY_RESET	U(0x82000016)

/* PTP CRB Register Offsets within RPI5_TPM2_CRB_BASE (0x00210000) */
#define CRB_LOC_STATE			U(0x00)
#define CRB_LOC_CTRL			U(0x08)
#define CRB_LOC_STS			U(0x0C)
#define CRB_INTF_ID			U(0x30)
#define CRB_VID_DID			U(0x34)
#define CRB_CTRL_REQ			U(0x40)
#define CRB_CTRL_STS			U(0x44)
#define CRB_CTRL_CANCEL			U(0x48)
#define CRB_CTRL_START			U(0x4C)
#define CRB_CTRL_INT_EN			U(0x50)
#define CRB_CTRL_INT_STS		U(0x54)
#define CRB_CTRL_CMD_SIZE		U(0x58)
#define CRB_CTRL_CMD_PA_LO		U(0x5C)
#define CRB_CTRL_CMD_PA_HI		U(0x60)
#define CRB_CTRL_RSP_SIZE		U(0x64)
#define CRB_CTRL_RSP_PA_LO		U(0x68)
#define CRB_CTRL_RSP_PA_HI		U(0x6C)
#define CRB_DATA_BUFFER_OFF		U(0x80)
#define CRB_DATA_BUFFER_SIZE		U(0xF80)

/* PCCT Generic Shared Memory Offsets within RPI5_PCCT_SHM_BASE (0x00219000) */
#define PCC_SIGNATURE_OFF		U(0x00)
#define PCC_COMMAND_OFF			U(0x04)
#define PCC_STATUS_OFF			U(0x06)
#define PCC_DESIRED_PERF_OFF		U(0x08) /* PCC offset 0x00 */
#define PCC_CURRENT_MHZ_OFF		U(0x0C) /* PCC offset 0x04 */
#define PCC_REF_COUNTER_OFF		U(0x10) /* PCC offset 0x08 (64-bit) */
#define PCC_DELIV_COUNTER_OFF		U(0x18) /* PCC offset 0x10 (64-bit) */
#define PCC_PERF_LIMITED_OFF		U(0x20) /* PCC offset 0x18 */
#define PCC_MAX_MHZ_OFF			U(0x24) /* Dynamic ARM max MHz (from VPU config.txt arm_freq) */

#define RPI5_CPU_MIN_MHZ		U(600)
#define RPI5_CPU_NOMINAL_MHZ		U(2400)
#define RPI5_CPU_ABS_MAX_MHZ		U(3200)

#define TICKS_PER_MS			(SYS_COUNTER_FREQ_IN_TICKS / ULL(1000))

static spinlock_t s_mbox_lock;
static spinlock_t s_ftpm_lock;
static spinlock_t s_nvram_lock;
static spinlock_t s_cppc_lock;

static uint8_t  s_ftpm_slot_buf[RPI5_FTPM_SLOT_SIZE] __aligned(16);
static uint8_t  s_ftpm_last_sha256[32];
static uint64_t s_ftpm_seq;
static uint64_t s_board_serial;
static uint32_t s_eeprom_epoch;
static uint32_t s_spi_nvram_ready;
static uint32_t s_spi_nvram_err = RPI5_NVRAM_ERR_OLD_EEPROM;
static uint32_t s_spi_last_status;
static int      s_cached_lba = -1;
static int      s_factory_reset_locked;

static uint32_t s_cur_cpu_mhz = RPI5_CPU_NOMINAL_MHZ;
static uint32_t s_max_cpu_mhz = RPI5_CPU_NOMINAL_MHZ;
static uint64_t s_last_cntpct;
static uint64_t s_ref_perf_acc;
static uint64_t s_deliv_perf_acc;

static inline u_register_t mbox_lock_irqsave(void)
{
	u_register_t daif = read_daif();

	write_daifset(DAIF_FIQ_BIT | DAIF_IRQ_BIT);
	isb();
	spin_lock(&s_mbox_lock);
	return daif;
}

static inline void mbox_unlock_irqrestore(u_register_t daif)
{
	spin_unlock(&s_mbox_lock);
	write_daif(daif);
	isb();
}

static int rpi5_mbox_call_ms(uint32_t timeout_ms)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t bus_addr = MBOX_DMA_BUS_OFFSET | (uint32_t)RPI5_MBOX_DMA_BASE | MBOX_CHAN_PROP;
	uint64_t start;
	uint64_t timeout_ticks = (uint64_t)timeout_ms * TICKS_PER_MS;
	uint64_t drain_ticks   = ULL(50) * TICKS_PER_MS;

	start = read_cntpct_el0();
	while ((mmio_read_32(RPI3_MBOX_BASE + MBOX_STATUS_OFF) & MBOX_STATUS_EMPTY) == 0U) {
		(void)mmio_read_32(RPI3_MBOX_BASE + MBOX_READ_OFF);
		if ((read_cntpct_el0() - start) >= drain_ticks) {
			break;
		}
	}

	start = read_cntpct_el0();
	while ((mmio_read_32(RPI3_MBOX_BASE + MBOX_STATUS_OFF) & MBOX_STATUS_FULL) != 0U) {
		if ((read_cntpct_el0() - start) >= drain_ticks) {
			return -1;
		}
	}

	dsbsy();
	mmio_write_32(RPI3_MBOX_BASE + MBOX_WRITE_OFF, bus_addr);
	dsbsy();

	start = read_cntpct_el0();
	for (;;) {
		if ((mmio_read_32(RPI3_MBOX_BASE + MBOX_STATUS_OFF) & MBOX_STATUS_EMPTY) == 0U) {
			uint32_t resp = mmio_read_32(RPI3_MBOX_BASE + MBOX_READ_OFF);
			if ((resp & 0xFU) == MBOX_CHAN_PROP) {
				dsbsy();
				return (buf[1] == 0x80000000U) ? 0 : -1;
			}
		}
		if ((read_cntpct_el0() - start) >= timeout_ticks) {
			return -1;
		}
	}
}

static uint64_t rpi5_get_board_serial(void)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint64_t serial = 0;
	u_register_t daif = mbox_lock_irqsave();

	buf[0] = 8U * 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_GET_BOARD_SERIAL;
	buf[3] = 8U;
	buf[4] = 0U;
	buf[5] = 0U;
	buf[6] = 0U;
	buf[7] = 0U;
	if (rpi5_mbox_call_ms(100U) == 0) {
		serial = ((uint64_t)buf[6] << 32) | buf[5];
	}

	mbox_unlock_irqrestore(daif);
	return serial;
}

static uint32_t rpi5_get_firmware_revision(void)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t rev = 0U;
	u_register_t daif = mbox_lock_irqsave();

	buf[0] = 7U * 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_GET_FW_REVISION;
	buf[3] = 4U;
	buf[4] = 0U;
	buf[5] = 0U;
	buf[6] = 0U;
	if (rpi5_mbox_call_ms(100U) == 0 && (buf[4] & 0x80000000U) != 0U) {
		rev = buf[5];
	}

	mbox_unlock_irqrestore(daif);
	return rev;
}

static int rpi5_spi_xfer(uint32_t cmd, uint32_t spi_addr, void *data, uint32_t len)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t words_data;
	u_register_t daif;
	int rc = -1;

	if (len == 0U || len > RPI5_SPI_SECTOR_SIZE || (len & 3U) != 0U) {
		return -1;
	}
	if (spi_addr < RPI5_SPI_ALLOWED_BASE ||
	    spi_addr > RPI5_SPI_ALLOWED_END ||
	    len > (RPI5_SPI_ALLOWED_END - spi_addr)) {
		return -1;
	}

	words_data = len / 4U;
	daif = mbox_lock_irqsave();

	buf[0] = 20U + 12U + len + 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_SET_SPI_EEPROM;
	buf[3] = 12U + len;
	buf[4] = 12U + len;
	buf[5] = cmd;
	buf[6] = spi_addr;
	buf[7] = len;

	if (cmd == SPI_CMD_WRITE) {
		if (!data) {
			mbox_unlock_irqrestore(daif);
			return -1;
		}
		memcpy((void *)&buf[8], data, len);
	} else if (cmd == SPI_CMD_ERASE) {
		memset((void *)&buf[8], 0xFF, len);
	}
	buf[8U + words_data] = 0U;

	s_spi_last_status = 0xFFFFFFFFU;
	if (rpi5_mbox_call_ms(2500U) == 0 &&
	    (buf[4] & 0x80000000U) != 0U) {
		s_spi_last_status = buf[5];
		if ((buf[5] & 0x80000000U) == 0U) {
			if (cmd == SPI_CMD_READ && data != NULL) {
				memcpy(data, (const void *)&buf[8], len);
			}
			rc = 0;
		}
	}

	mbox_unlock_irqrestore(daif);
	return rc;
}

static int rpi5_spi_read_4k(uint32_t spi_addr, void *dst_4k)
{
	if ((spi_addr & (RPI5_SPI_SECTOR_SIZE - 1U)) != 0U || dst_4k == NULL) {
		return -1;
	}
	return rpi5_spi_xfer(SPI_CMD_READ, spi_addr, dst_4k, RPI5_SPI_SECTOR_SIZE);
}

static int rpi5_spi_erase_4k(uint32_t spi_addr)
{
	if ((spi_addr & (RPI5_SPI_SECTOR_SIZE - 1U)) != 0U) {
		return -1;
	}
	return rpi5_spi_xfer(SPI_CMD_ERASE, spi_addr, NULL, RPI5_SPI_SECTOR_SIZE);
}

static int rpi5_spi_write_pages(uint32_t spi_addr, const void *src, uint32_t len)
{
	if (src == NULL ||
	    len < RPI5_SPI_PAGE_SIZE ||
	    len > RPI5_SPI_SECTOR_SIZE ||
	    (len & (RPI5_SPI_PAGE_SIZE - 1U)) != 0U ||
	    (spi_addr & (RPI5_SPI_PAGE_SIZE - 1U)) != 0U) {
		return -1;
	}
	return rpi5_spi_xfer(SPI_CMD_WRITE, spi_addr, (void *)(uintptr_t)src, len);
}

static uint32_t rpi5_set_arm_clock_mhz(uint32_t target_mhz)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t actual_hz = 0;
	u_register_t daif;

	if (target_mhz < RPI5_CPU_MIN_MHZ) {
		target_mhz = RPI5_CPU_MIN_MHZ;
	} else if (target_mhz > s_max_cpu_mhz) {
		target_mhz = s_max_cpu_mhz;
	}

	daif = mbox_lock_irqsave();
	buf[0] = 9U * 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_SET_CLOCK_RATE;
	buf[3] = 12U;
	buf[4] = 12U;
	buf[5] = MBOX_CLOCK_ID_ARM;
	buf[6] = target_mhz * 1000000U;
	buf[7] = 0U; /* allow turbo voltage scaling */
	buf[8] = 0U;
	if (rpi5_mbox_call_ms(100U) == 0 && buf[6] != 0U) {
		actual_hz = buf[6];
	}
	mbox_unlock_irqrestore(daif);

	return (actual_hz != 0U) ? (actual_hz / 1000000U) : target_mhz;
}

static uint32_t rpi5_get_arm_max_clock_mhz(void)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t max_hz = 0;
	uint32_t mhz;
	u_register_t daif = mbox_lock_irqsave();

	buf[0] = 8U * 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_GET_MAX_CLOCK_RATE;
	buf[3] = 8U;
	buf[4] = 4U;
	buf[5] = MBOX_CLOCK_ID_ARM;
	buf[6] = 0U;
	buf[7] = 0U;
	if (rpi5_mbox_call_ms(100U) == 0 && buf[6] != 0U) {
		max_hz = buf[6];
	}
	mbox_unlock_irqrestore(daif);

	mhz = (max_hz != 0U) ? (max_hz / 1000000U) : RPI5_CPU_NOMINAL_MHZ;
	if (mhz < RPI5_CPU_MIN_MHZ) {
		mhz = RPI5_CPU_MIN_MHZ;
	} else if (mhz > RPI5_CPU_ABS_MAX_MHZ) {
		mhz = RPI5_CPU_ABS_MAX_MHZ;
	}
	return mhz;
}

static uint32_t rpi5_get_arm_clock_mhz(void)
{
	volatile uint32_t *buf = (volatile uint32_t *)(uintptr_t)RPI5_MBOX_DMA_BASE;
	uint32_t actual_hz = 0;
	u_register_t daif = mbox_lock_irqsave();

	buf[0] = 8U * 4U;
	buf[1] = 0U;
	buf[2] = MBOX_TAG_GET_CLOCK_RATE;
	buf[3] = 8U;
	buf[4] = 4U;
	buf[5] = MBOX_CLOCK_ID_ARM;
	buf[6] = 0U;
	buf[7] = 0U;
	if (rpi5_mbox_call_ms(100U) == 0 && buf[6] != 0U) {
		actual_hz = buf[6];
	}
	mbox_unlock_irqrestore(daif);

	return (actual_hz != 0U) ? (actual_hz / 1000000U) : RPI5_CPU_NOMINAL_MHZ;
}

static void rpi5_cppc_update_counters_locked(void)
{
	uint64_t now = read_cntpct_el0();
	uint64_t delta = (now >= s_last_cntpct) ? (now - s_last_cntpct) : 0ULL;
	uint32_t ref_mhz = (s_max_cpu_mhz < RPI5_CPU_NOMINAL_MHZ)
			   ? s_max_cpu_mhz : RPI5_CPU_NOMINAL_MHZ;
	s_last_cntpct = now;

	/* Scale 54 MHz timer ticks into proportional reference & delivered counts */
	s_ref_perf_acc   += delta * (uint64_t)ref_mhz;
	s_deliv_perf_acc += delta * (uint64_t)s_cur_cpu_mhz;

	mmio_write_64(RPI5_PCCT_SHM_BASE + PCC_REF_COUNTER_OFF, s_ref_perf_acc);
	mmio_write_64(RPI5_PCCT_SHM_BASE + PCC_DELIV_COUNTER_OFF, s_deliv_perf_acc);
	mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_CURRENT_MHZ_OFF, s_cur_cpu_mhz);
}

static uint64_t rpi5_el3_fiq_handler(uint32_t id, uint32_t flags,
				     void *handle, void *cookie)
{
	uint32_t iar;
	uint32_t intid;

	(void)id;
	(void)flags;
	(void)handle;
	(void)cookie;

	iar   = plat_ic_acknowledge_interrupt();
	intid = plat_ic_get_interrupt_id(iar);

	if (intid == MIP_CPPC_GIC_INTID) {
		spin_lock(&s_cppc_lock);

		/* Ensure PoC coherency in case any OS maps PCCT shared memory cacheable */
		inv_dcache_range(RPI5_PCCT_SHM_BASE, 0x40U);

		/* Clear MIP0 vector 63 immediately */
		mmio_write_32(BCM2712_MIP0_BASE + MIP_INT_CLEAR, MIP_CPPC_VECTOR);

		rpi5_cppc_update_counters_locked();

		uint16_t cmd = mmio_read_16(RPI5_PCCT_SHM_BASE + PCC_COMMAND_OFF);
		if ((cmd & 0xFFU) == 0x01U) {
			uint32_t desired = mmio_read_32(RPI5_PCCT_SHM_BASE + PCC_DESIRED_PERF_OFF);
			if (desired != 0U && desired != s_cur_cpu_mhz) {
				s_cur_cpu_mhz = rpi5_set_arm_clock_mhz(desired);
				mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_CURRENT_MHZ_OFF, s_cur_cpu_mhz);
			}
		}

		/* Set CommandComplete = 1, Error = 0 */
		mmio_write_16(RPI5_PCCT_SHM_BASE + PCC_STATUS_OFF, 0x0001U);
		flush_dcache_range(RPI5_PCCT_SHM_BASE, 0x40U);
		dsbsy();

		spin_unlock(&s_cppc_lock);
	}

	if (intid < 1020U) {
		plat_ic_end_of_interrupt(iar);
	}
	return 0ULL;
}

static int rpi5_ftpm_read_slot(uint32_t slot_base, uint8_t dst_slot[RPI5_FTPM_SLOT_SIZE], uint64_t *out_seq)
{
	uint64_t magic;

	if (rpi5_spi_read_4k(slot_base, dst_slot) != 0) {
		return -1;
	}
	memcpy(&magic, dst_slot, sizeof(magic));
	if (magic != ULL(0x314D505446575052)) {
		return -1;
	}
	for (uint32_t s = 1U; s < 5U; s++) {
		if (rpi5_spi_read_4k(slot_base + (s * RPI5_SPI_SECTOR_SIZE),
				     dst_slot + (s * RPI5_SPI_SECTOR_SIZE)) != 0) {
			return -1;
		}
	}
	return rpi5_ftpm_verify_slot(s_board_serial, dst_slot, out_seq);
}

static int rpi5_ftpm_flush_to_spi_locked(int *out_flushed)
{
	uint8_t cur_sha[32];
	uint64_t next_seq;
	uint32_t slot_base;

	if (out_flushed != NULL) {
		*out_flushed = 0;
	}
	if (!s_spi_nvram_ready || !rpi5_ftpm_is_nv_dirty()) {
		return 0;
	}

	rpi5_ftpm_digest_nv(cur_sha);
	if (s_ftpm_seq > 0ULL && memcmp(cur_sha, s_ftpm_last_sha256, sizeof(cur_sha)) == 0) {
		rpi5_ftpm_clear_nv_dirty();
		return 0;
	}

	next_seq = s_ftpm_seq + 1ULL;
	slot_base = ((next_seq & 1ULL) != 0ULL) ? RPI5_SPI_FTPM_SLOT_A : RPI5_SPI_FTPM_SLOT_B;

	if (rpi5_ftpm_seal_nv(s_board_serial, next_seq, s_ftpm_slot_buf) != 0) {
		return -1;
	}

	for (uint32_t s = 0U; s < 5U; s++) {
		if (rpi5_spi_erase_4k(slot_base + (s * RPI5_SPI_SECTOR_SIZE)) != 0) {
			return -1;
		}
	}
	/* Write ciphertext payload sectors 1..4 first, commit header sector 0 last */
	for (uint32_t s = 1U; s < 5U; s++) {
		if (rpi5_spi_write_pages(slot_base + (s * RPI5_SPI_SECTOR_SIZE),
					 s_ftpm_slot_buf + (s * RPI5_SPI_SECTOR_SIZE),
					 RPI5_SPI_SECTOR_SIZE) != 0) {
			return -1;
		}
	}
	if (rpi5_spi_write_pages(slot_base, s_ftpm_slot_buf, RPI5_SPI_SECTOR_SIZE) != 0) {
		return -1;
	}

	s_ftpm_seq = next_seq;
	memcpy(s_ftpm_last_sha256, cur_sha, sizeof(cur_sha));
	if (out_flushed != NULL) {
		*out_flushed = 1;
	}
	return 0;
}

static void rpi5_tpm2_crb_init_regs(void)
{
	memset((void *)(uintptr_t)RPI5_TPM2_CRB_BASE, 0, 0x1000U);
	memset((void *)(uintptr_t)RPI5_TPM2_LOG_BASE, 0, 0x8000U);

	/* PTP_CRB_LOCALITY_STATE: VALID(bit7) | LOCALITY_ASSIGNED(bit1) | ESTABLISHED(bit0) */
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STATE, 0x00000083U);
	/* PTP_CRB_LOCALITY_STATUS: GRANTED(bit0) */
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STS, 0x00000001U);
	/*
	 * PTP_CRB_INTERFACE_IDENTIFIER:
	 *   InterfaceType = 0x1 (CRB), InterfaceVersion = 0x1,
	 *   CapCRBIdleBypass = 1 (bit 9), CapDataXferSizeSupport = 0x3 (bits 12:11),
	 *   CapCRB = 1 (bit 14), InterfaceSelector = 0x1 (bits 18:17), IntfSelLock = 1 (bit 19)
	 */
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_INTF_ID, 0x000A5A11U);
	/* VID = 0x1414 (Microsoft), DID = 0x0001 */
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_VID_DID, 0x00011414U);

	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_CMD_SIZE, CRB_DATA_BUFFER_SIZE);
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_CMD_PA_LO,
		      (uint32_t)(RPI5_TPM2_CRB_BASE + CRB_DATA_BUFFER_OFF));
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_CMD_PA_HI, 0U);

	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_RSP_SIZE, CRB_DATA_BUFFER_SIZE);
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_RSP_PA_LO,
		      (uint32_t)(RPI5_TPM2_CRB_BASE + CRB_DATA_BUFFER_OFF));
	mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_RSP_PA_HI, 0U);
	dsbsy();
}

static void rpi5_tpm2_handle_smc(void)
{
	uint32_t loc_ctrl;
	uint32_t ctrl_req;
	uint32_t ctrl_start;

	spin_lock(&s_ftpm_lock);

	loc_ctrl = mmio_read_32(RPI5_TPM2_CRB_BASE + CRB_LOC_CTRL);
	if ((loc_ctrl & 0x1U) != 0U) {
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STS, 0x1U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STATE, 0x83U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_CTRL, 0U);
	} else if ((loc_ctrl & 0x2U) != 0U) {
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STS, 0x0U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_STATE, 0x81U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_LOC_CTRL, 0U);
	}

	ctrl_req = mmio_read_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_REQ);
	if ((ctrl_req & 0x1U) != 0U) {
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_STS, 0x0U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_REQ, 0x0U);
	} else if ((ctrl_req & 0x2U) != 0U) {
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_STS, 0x2U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_REQ, 0x0U);
	}

	ctrl_start = mmio_read_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_START);
	if ((ctrl_start & 0x1U) != 0U) {
		uint8_t *buf = (uint8_t *)(uintptr_t)(RPI5_TPM2_CRB_BASE + CRB_DATA_BUFFER_OFF);
		uint32_t cmd_len = ((uint32_t)buf[2] << 24) |
				   ((uint32_t)buf[3] << 16) |
				   ((uint32_t)buf[4] << 8)  |
				   (uint32_t)buf[5];

		if (cmd_len >= 10U && cmd_len <= CRB_DATA_BUFFER_SIZE) {
			uint32_t resp_len = 0;
			rpi5_ftpm_exec(0, buf, cmd_len, CRB_DATA_BUFFER_SIZE, &resp_len);
			if (s_spi_nvram_ready && rpi5_ftpm_is_nv_dirty()) {
				(void)rpi5_ftpm_flush_to_spi_locked(NULL);
			}
		} else {
			/* TPM_ST_NO_SESSIONS (0x8001), size = 10, TPM_RC_COMMAND_SIZE (0x0142) */
			static const uint8_t err_rsp[10] = {
				0x80, 0x01, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x01, 0x42
			};
			memcpy(buf, err_rsp, sizeof(err_rsp));
		}

		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_STS, 0x0U);
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_CANCEL, 0x0U);
		dsbsy();
		mmio_write_32(RPI5_TPM2_CRB_BASE + CRB_CTRL_START, 0x0U);
		dsbsy();
	}

	spin_unlock(&s_ftpm_lock);
}

static uintptr_t rpi5_sip_handler(uint32_t smc_fid, u_register_t x1,
				  u_register_t x2, u_register_t x3,
				  u_register_t x4, void *cookie,
				  void *handle, u_register_t flags)
{
	(void)cookie;
	(void)flags;

	switch (smc_fid) {
	case RPI5_SMC32_TPM2_START:
	case RPI5_SMC64_TPM2_START:
		rpi5_tpm2_handle_smc();
		SMC_RET1(handle, 0);

	case RPI5_SMC32_FTPM_SAVE_NV: {
		int flushed = 0;
		int rc;
		spin_lock(&s_ftpm_lock);
		rc = rpi5_ftpm_flush_to_spi_locked(&flushed);
		spin_unlock(&s_ftpm_lock);
		SMC_RET2(handle, (rc == 0) ? 0 : (u_register_t)-1, (u_register_t)flushed);
	}

	case RPI5_SMC32_FTPM_LOCK_NV:
		s_factory_reset_locked = 1;
		dsbsy();
		SMC_RET1(handle, 0);

	case RPI5_SMC32_NVRAM_GET_INFO:
		SMC_RET4(handle,
			 (u_register_t)s_spi_nvram_ready,
			 (u_register_t)s_eeprom_epoch,
			 (u_register_t)s_spi_nvram_err,
			 (u_register_t)(s_spi_nvram_ready ? RPI5_SPI_UEFI_SIZE : s_spi_last_status));

	case RPI5_SMC32_NVRAM_LOAD_4K: {
		int rc = -1;
		if (s_spi_nvram_ready && x1 < RPI5_SPI_UEFI_BLOCKS) {
			spin_lock(&s_nvram_lock);
			if (s_cached_lba == (int)x1) {
				rc = 0;
			} else {
				rc = rpi5_spi_read_4k(RPI5_SPI_UEFI_BASE + ((uint32_t)x1 * RPI5_SPI_SECTOR_SIZE),
						      (void *)(uintptr_t)RPI5_NVRAM_STAGE_BASE);
				s_cached_lba = (rc == 0) ? (int)x1 : -1;
			}
			spin_unlock(&s_nvram_lock);
		}
		SMC_RET1(handle, (rc == 0) ? 0 : (u_register_t)-1);
	}

	case RPI5_SMC64_NVRAM_GET_STAGE32: {
		uint64_t q0, q1, q2, q3;
		if (x1 > (RPI5_SPI_SECTOR_SIZE - 32U) || (x1 & 7U) != 0U) {
			SMC_RET4(handle, 0, 0, 0, 0);
		}
		spin_lock(&s_nvram_lock);
		{
			const volatile uint64_t *p =
				(const volatile uint64_t *)(uintptr_t)(RPI5_NVRAM_STAGE_BASE + (uintptr_t)x1);
			q0 = p[0];
			q1 = p[1];
			q2 = p[2];
			q3 = p[3];
		}
		spin_unlock(&s_nvram_lock);
		SMC_RET4(handle, q0, q1, q2, q3);
	}

	case RPI5_SMC64_NVRAM_SET_STAGE24: {
		uint64_t tmp[3];
		uint32_t avail;
		uint32_t copy_len;
		if (x1 >= RPI5_SPI_SECTOR_SIZE) {
			SMC_RET1(handle, (u_register_t)-1);
		}
		tmp[0] = (uint64_t)x2;
		tmp[1] = (uint64_t)x3;
		tmp[2] = (uint64_t)x4;
		avail = RPI5_SPI_SECTOR_SIZE - (uint32_t)x1;
		copy_len = (avail < 24U) ? avail : 24U;
		spin_lock(&s_nvram_lock);
		memcpy((void *)(uintptr_t)(RPI5_NVRAM_STAGE_BASE + (uintptr_t)x1), tmp, copy_len);
		s_cached_lba = -1;
		dsbsy();
		spin_unlock(&s_nvram_lock);
		SMC_RET1(handle, 0);
	}

	case RPI5_SMC32_NVRAM_WRITE_PAGES: {
		int rc = -1;
		if (s_spi_nvram_ready &&
		    x1 < RPI5_SPI_UEFI_BLOCKS &&
		    x2 < RPI5_SPI_SECTOR_SIZE &&
		    (x2 & (RPI5_SPI_PAGE_SIZE - 1U)) == 0U &&
		    x3 >= RPI5_SPI_PAGE_SIZE &&
		    x3 <= RPI5_SPI_SECTOR_SIZE &&
		    (x3 & (RPI5_SPI_PAGE_SIZE - 1U)) == 0U &&
		    (x2 + x3) <= RPI5_SPI_SECTOR_SIZE) {
			spin_lock(&s_nvram_lock);
			s_cached_lba = -1;
			rc = rpi5_spi_write_pages(
				RPI5_SPI_UEFI_BASE + ((uint32_t)x1 * RPI5_SPI_SECTOR_SIZE) + (uint32_t)x2,
				(const void *)(uintptr_t)(RPI5_NVRAM_STAGE_BASE + (uintptr_t)x2),
				(uint32_t)x3);
			spin_unlock(&s_nvram_lock);
		}
		SMC_RET1(handle, (rc == 0) ? 0 : (u_register_t)-1);
	}

	case RPI5_SMC32_NVRAM_ERASE_4K: {
		int rc = -1;
		if (s_spi_nvram_ready && x1 < RPI5_SPI_UEFI_BLOCKS) {
			spin_lock(&s_nvram_lock);
			s_cached_lba = -1;
			rc = rpi5_spi_erase_4k(RPI5_SPI_UEFI_BASE + ((uint32_t)x1 * RPI5_SPI_SECTOR_SIZE));
			spin_unlock(&s_nvram_lock);
		}
		SMC_RET1(handle, (rc == 0) ? 0 : (u_register_t)-1);
	}

	case RPI5_SMC32_NVRAM_FACTORY_RESET: {
		int rc = 0;
		if (!s_spi_nvram_ready || s_factory_reset_locked || (x1 != 1U && x1 != 2U)) {
			SMC_RET1(handle, (u_register_t)-1);
		}
		spin_lock(&s_nvram_lock);
		s_cached_lba = -1;
		for (uint32_t lba = 0U; lba < RPI5_SPI_UEFI_BLOCKS; lba++) {
			if (rpi5_spi_erase_4k(RPI5_SPI_UEFI_BASE + (lba * RPI5_SPI_SECTOR_SIZE)) != 0) {
				rc = -1;
				break;
			}
		}
		spin_unlock(&s_nvram_lock);

		if (rc == 0 && x1 == 2U) {
			spin_lock(&s_ftpm_lock);
			for (uint32_t s = 0U; s < 5U; s++) {
				if (rpi5_spi_erase_4k(RPI5_SPI_FTPM_SLOT_A + (s * RPI5_SPI_SECTOR_SIZE)) != 0 ||
				    rpi5_spi_erase_4k(RPI5_SPI_FTPM_SLOT_B + (s * RPI5_SPI_SECTOR_SIZE)) != 0) {
					rc = -1;
					break;
				}
			}
			if (rc == 0) {
				s_ftpm_seq = 0ULL;
				memset(s_ftpm_last_sha256, 0, sizeof(s_ftpm_last_sha256));
				rpi5_ftpm_factory_reset(s_board_serial);
				rc = rpi5_ftpm_flush_to_spi_locked(NULL);
			}
			spin_unlock(&s_ftpm_lock);
		}
		SMC_RET1(handle, (rc == 0) ? 0 : (u_register_t)-1);
	}

	default:
		SMC_RET1(handle, SMC_UNK);
	}
}

DECLARE_RT_SVC(
	rpi5_sip_svc,
	OEN_SIP_START,
	OEN_SIP_END,
	SMC_TYPE_FAST,
	NULL,
	rpi5_sip_handler
);

void plat_rpi_bl31_custom_setup(void)
{
	uint32_t flags = 0U;

	s_board_serial = rpi5_get_board_serial();
	s_eeprom_epoch = rpi5_get_firmware_revision();

	if (s_eeprom_epoch < RPI5_MIN_EEPROM_EPOCH) {
		s_spi_nvram_ready = 0U;
		s_spi_nvram_err   = RPI5_NVRAM_ERR_OLD_EEPROM;
		ERROR("RasPutWin: SPI EEPROM timestamp %u < required %u (2026-12-02)\n",
		      s_eeprom_epoch, RPI5_MIN_EEPROM_EPOCH);
	} else if (rpi5_spi_read_4k(RPI5_SPI_UEFI_BASE,
				    (void *)(uintptr_t)RPI5_NVRAM_STAGE_BASE) != 0) {
		s_spi_nvram_ready = 0U;
		if (s_spi_last_status == 0xFFFFFFFFU || s_spi_last_status == 0x80000003U) {
			s_spi_nvram_err = RPI5_NVRAM_ERR_SPI_GPIO;
			ERROR("RasPutWin: SPI GPIO claimed by OS (status=0x%x)\n", s_spi_last_status);
		} else {
			s_spi_nvram_err = RPI5_NVRAM_ERR_SPI_IO;
			ERROR("RasPutWin: SPI EEPROM probe read at 0x%x failed (status=0x%x)\n",
			      RPI5_SPI_UEFI_BASE, s_spi_last_status);
		}
	} else {
		s_spi_nvram_ready = 1U;
		s_spi_nvram_err   = RPI5_NVRAM_ERR_NONE;
		s_cached_lba      = 0;
		INFO("RasPutWin: SPI EEPROM NVRAM online (EEPROM epoch=%u)\n", s_eeprom_epoch);
	}

	/* 1. Initialize fTPM 2.0 in EL3 with encrypted SPI A/B persistence */
	rpi5_tpm2_crb_init_regs();
	if (s_spi_nvram_ready != 0U) {
		uint64_t seq_a = 0ULL, seq_b = 0ULL;
		int valid_a = (rpi5_ftpm_read_slot(RPI5_SPI_FTPM_SLOT_A, s_ftpm_slot_buf, &seq_a) == 0);
		int valid_b = (rpi5_ftpm_read_slot(RPI5_SPI_FTPM_SLOT_B, s_ftpm_slot_buf, &seq_b) == 0);
		uint32_t chosen_slot = 0U;
		uint64_t chosen_seq  = 0ULL;

		if (valid_a && valid_b) {
			if (seq_b > seq_a) {
				chosen_slot = RPI5_SPI_FTPM_SLOT_B;
				chosen_seq  = seq_b;
			} else {
				chosen_slot = RPI5_SPI_FTPM_SLOT_A;
				chosen_seq  = seq_a;
			}
		} else if (valid_b) {
			chosen_slot = RPI5_SPI_FTPM_SLOT_B;
			chosen_seq  = seq_b;
		} else if (valid_a) {
			chosen_slot = RPI5_SPI_FTPM_SLOT_A;
			chosen_seq  = seq_a;
		}

		if (chosen_slot != 0U &&
		    rpi5_ftpm_read_slot(chosen_slot, s_ftpm_slot_buf, &chosen_seq) == 0 &&
		    rpi5_ftpm_unseal_and_load(s_board_serial, s_ftpm_slot_buf) == 0) {
			s_ftpm_seq = chosen_seq;
			rpi5_ftpm_digest_nv(s_ftpm_last_sha256);
			INFO("RasPutWin: fTPM 2.0 NV restored from SPI (seq=%llu)\n",
			     (unsigned long long)s_ftpm_seq);
		} else {
			rpi5_ftpm_init(s_board_serial);
			s_ftpm_seq = 0ULL;
			if (rpi5_ftpm_flush_to_spi_locked(NULL) == 0) {
				INFO("RasPutWin: fTPM 2.0 NV initialized & committed to SPI\n");
			} else {
				WARN("RasPutWin: fTPM 2.0 NV initial SPI commit failed\n");
			}
		}
	} else {
		rpi5_ftpm_init(s_board_serial);
	}
	INFO("RasPutWin: TrustZone fTPM 2.0 CRB initialized at 0x%llx\n",
	     (unsigned long long)RPI5_TPM2_CRB_BASE);

	/* 2. Initialize PCCT Subspace 0 shared memory & MIP0 Group 0 FIQ doorbell */
	memset((void *)(uintptr_t)RPI5_PCCT_SHM_BASE, 0, 0x1000U);
	s_max_cpu_mhz = rpi5_get_arm_max_clock_mhz();
	s_cur_cpu_mhz = rpi5_get_arm_clock_mhz();
	s_last_cntpct = read_cntpct_el0();
	mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_SIGNATURE_OFF, 0x50434300U); /* "PCC\0" */
	mmio_write_16(RPI5_PCCT_SHM_BASE + PCC_STATUS_OFF, 0x0001U);        /* CommandComplete=1 */
	mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_DESIRED_PERF_OFF, s_cur_cpu_mhz);
	mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_CURRENT_MHZ_OFF, s_cur_cpu_mhz);
	mmio_write_32(RPI5_PCCT_SHM_BASE + PCC_MAX_MHZ_OFF, s_max_cpu_mhz);
	rpi5_cppc_update_counters_locked();

	/* Configure MIP0 vector 63: mask VPU, level-sensitive, unmask HOST bit 63 */
	mmio_write_32(BCM2712_MIP0_BASE + MIP_INT_CLEAR, MIP_CPPC_VECTOR);
	mmio_write_32(BCM2712_MIP0_BASE + MIP_INT_MASKL_VPU, 0xFFFFFFFFU);
	mmio_write_32(BCM2712_MIP0_BASE + MIP_INT_MASKH_VPU, 0xFFFFFFFFU);
	mmio_clrbits_32(BCM2712_MIP0_BASE + MIP_INT_CFGH_HOST, (1U << 31));
	mmio_write_32(BCM2712_MIP0_BASE + MIP_INT_MASKH_HOST, 0x7FFFFFFFU);

	set_interrupt_rm_flag(flags, NON_SECURE);
	if (register_interrupt_type_handler(INTR_TYPE_EL3, rpi5_el3_fiq_handler, flags) != 0) {
		WARN("RasPutWin: Failed to register EL3 CPPC FIQ handler\n");
	} else {
		INFO("RasPutWin: PCCT/CPPC EL3 doorbell armed on MIP0 vec 63 (ARM=%u MHz)\n",
		     s_cur_cpu_mhz);
	}
}
