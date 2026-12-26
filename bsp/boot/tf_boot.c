/* Boot this T113-S3 from the fixed, CRC-checked SD boot area. */
#include "common.h"
#include "dram.h"
#include "sunxi_clk.h"
#include "sunxi_wdg.h"
#include "sdmmc.h"
#include "arm32.h"
#include "debug.h"
#include "board.h"
#include "reg-ccu.h"
#include <asm/armv7.h>
#include <asm/secure.h>
#include <psci.h>
#include "recovery_extents.h"

static uint32_t crc32(const uint8_t *data, uint32_t size)
{
    static uint32_t table[256];
    if (table[1] == 0) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t value = n;
            for (unsigned int bit = 0; bit < 8; ++bit)
                value = (value >> 1) ^ ((0u - (value & 1u)) & 0xedb88320u);
            table[n] = value;
        }
    }
    uint32_t crc = ~0u;
    for (uint32_t i = 0; i < size; ++i)
        crc = (crc >> 8) ^ table[(crc ^ data[i]) & 255u];
    return ~crc;
}

static void read_image(const char *name, uint8_t *dest, uint32_t sector,
                       uint32_t size, uint32_t expected)
{
    uint32_t count = (size + 511) / 512;
    if (sdmmc_blk_read(&card0, dest, sector, count) != count)
        fatal("%s SD read failed\r\n", name);
    uint32_t result = crc32(dest, size);
    info("TF %s CRC %08x expect %08x\r\n", name, result, expected);
    if (result != expected) fatal("SD CRC mismatch\r\n");
}

int main(void)
{
    /* UART3 is on APB1. Keep its source and divisor fixed across the handoff. */
    write32(T113_CCU_BASE + CCU_APB1_CLK_REG, 0);
    sunxi_usart_init(&USART_DBG, 115200);
    info("T113_TF_OSC24 SRAM\r\n");
    sunxi_clk_init();
    sunxi_wdg_set(0);
    for (unsigned int i = 0; i < 4; ++i) {
        info("T113_TF_HOSC cpu=%08x apb1=%08x\r\n",
             read32(T113_CCU_BASE + CCU_CPU_AXI_CFG_REG),
             read32(T113_CCU_BASE + CCU_APB1_CLK_REG));
        mdelay(1000);
    }
    info("T113_TF_DDR_BEGIN\r\n");
    if (sunxi_dram_init() != (128u << 20)) fatal("Expected 128 MiB DDR\r\n");
    info("T113_TF_DDR 128 MiB\r\n");
    if (sunxi_sdhci_init(&SDHCI) || sdmmc_init(&card0, &SDHCI))
        fatal("SDC0 initialization failed\r\n");
    info("T113_TF_SD_READY\r\n");
    uint8_t *kernel = (uint8_t *)0x45000000;
    uint8_t *tree = (uint8_t *)0x42800000;
    read_image("kernel", kernel, KERNEL_LBA, KERNEL_BYTES, KERNEL_CRC);
    read_image("dtb", tree, TREE_LBA, TREE_BYTES, TREE_CRC);
    const uint32_t *header = (const uint32_t *)kernel;
    if (header[9] != 0x016f2818u || header[10] >= KERNEL_BYTES)
        fatal("Invalid zImage header\r\n");
    unsigned int entry = (unsigned int)kernel + header[10];
    info("T113_TF_LINUX %08x\r\n", entry);
    arm32_mmu_disable();
    arm32_dcache_disable();
    arm32_icache_disable();
    arm32_interrupt_disable();
    if (armv7_init_nonsec()) fatal("PSCI init failed\r\n");
    void (*enter)(void *, unsigned long, unsigned long, unsigned long) = secure_ram_addr(_do_nonsec_entry);
    enter((void *)entry, 0, ~0ul, (unsigned long)tree);
    fatal("Linux returned\r\n");
    return 1;
}
int __aeabi_idiv0(int value) { fatal("division by zero\r\n"); return value; }
long long __aeabi_ldiv0(long long value) { fatal("division by zero\r\n"); return value; }
