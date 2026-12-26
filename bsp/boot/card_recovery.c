/* Read only the two files whose extents were verified on this physical recovery card. */
#include "common.h"
#include "dram.h"
#include "sunxi_clk.h"
#include "sunxi_wdg.h"
#include "sdmmc.h"
#include "arm32.h"
#include "debug.h"
#include "board.h"
#include "loaders.h"
#include <asm/armv7.h>
#include <asm/secure.h>
#include <psci.h>
#include "recovery_extents.h"

struct recovery_blob {
    uint8_t *dest;
    uint32_t bytes;
    uint32_t crc;
    uint32_t sector;
    uint32_t sectors;
};
static const struct recovery_blob images[] = {
    {(uint8_t *)0x45000000, KERNEL_BYTES, KERNEL_CRC, KERNEL_LBA, KERNEL_SECTORS},
    {(uint8_t *)0x42800000, TREE_BYTES, TREE_CRC, TREE_LBA, TREE_SECTORS}
};

static uint32_t blob_crc(const struct recovery_blob *blob)
{
    uint32_t crc = ~0u;
    for (uint32_t i = 0; i < blob->bytes; ++i) {
        crc ^= blob->dest[i];
        for (unsigned int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return ~crc;
}

static int key_ready(void)
{
    return (read32(UART_BASE(3) + 0x7c) & (1u << 3)) != 0;
}

static char key(void)
{
    char value;
    sunxi_usart_get(&USART_DBG, &value, 1);
    return value;
}

static int load_verified(int serial)
{
    for (unsigned int index = 0; index < 2; ++index) {
        const struct recovery_blob *blob = &images[index];
        if (serial) {
            info("UART_FILE %u %u\r\n", index, blob->bytes);
            for (uint32_t done = 0; done < blob->bytes;) {
                uint32_t chunk = blob->bytes - done;
                if (chunk > 512) chunk = 512;
                sunxi_usart_putc(&USART_DBG, '>');
                sunxi_usart_get(&USART_DBG, (char *)blob->dest + done, chunk);
                done += chunk;
            }
        } else {
            if (sdmmc_blk_read(&card0, blob->dest, blob->sector, blob->sectors) != blob->sectors)
                return 0;
        }
        uint32_t crc = blob_crc(blob);
        info("FILE %u CRC %08x EXPECT %08x\r\n", index, crc, blob->crc);
        if (crc != blob->crc) return 0;
    }
    return 1;
}

static void start_linux(int secure)
{
    const uint32_t *header = (const uint32_t *)images[0].dest;
    if (header[9] != 0x016f2818u || header[10] >= images[0].bytes) return;
    unsigned int entry = (unsigned int)images[0].dest + header[10];
    info("T113_RECOVERY_LINUX %08x\r\n", entry);
    sunxi_wdg_set(0);
    arm32_mmu_disable();
    arm32_dcache_disable();
    arm32_icache_disable();
    arm32_interrupt_disable();
    if (secure) {
        void (*boot)(unsigned long, unsigned long, unsigned long) = (void *)entry;
        boot(0, ~0ul, (unsigned long)images[1].dest);
    } else {
        if (armv7_init_nonsec()) fatal("PSCI init failed\r\n");
        void (*enter)(void *, unsigned long, unsigned long, unsigned long) = secure_ram_addr(_do_nonsec_entry);
        enter((void *)entry, 0, ~0ul, (unsigned long)images[1].dest);
    }
}

__attribute__((naked, noreturn))
static void enter_vendor(unsigned long tee, unsigned long uboot)
{
    /* The same register handoff as boot0_jmp_optee in Allwinner's T113 Boot0. */
    __asm__ volatile("add.w r3, r1, #0x200000\n"
                     "mov r2, r3\nmov lr, r1\nbx r0");
}

static void vendor_console(void)
{
    const struct recovery_blob vendor = {
        (uint8_t *)0x44000000, VENDOR_BYTES, VENDOR_CRC, VENDOR_LBA, VENDOR_SECTORS
    };
    if (sdmmc_blk_read(&card0, vendor.dest, vendor.sector, vendor.sectors) != vendor.sectors ||
        blob_crc(&vendor) != vendor.crc) {
        info("Vendor bundle CRC failed\r\n");
        return;
    }
    memcpy((void *)0x43000000, vendor.dest, VENDOR_UBOOT_LENGTH);
    memcpy((void *)0x41b00000, vendor.dest+0x100000, VENDOR_OPTEE_LENGTH);
    memcpy((void *)0x43200000, vendor.dest+0x150000, VENDOR_FDT_LENGTH);
    memcpy((void *)0x43300000, vendor.dest+0x160000, VENDOR_CONF_LENGTH);
    memcpy((void *)0x43380000, vendor.dest+0x164000, VENDOR_BOARD_LENGTH);
    info("T113_VENDOR_RECOVERY verified, entering OP-TEE\r\n");
    sunxi_wdg_set(0);
    arm32_mmu_disable();
    arm32_dcache_disable();
    arm32_icache_disable();
    arm32_interrupt_disable();
    enter_vendor(0x41b00000, 0x43000000);
}

int main(void)
{
    sunxi_clk_init();
    board_init();
    sunxi_wdg_set(0);
    if (sunxi_dram_init() != (128u << 20)) fatal("Expected 128 MiB\r\n");
    info("T113_CARD_RECOVERY DDR 128 MiB; R opens UART menu\r\n");
    int sd = sunxi_sdhci_init(&SDHCI) == 0 && sdmmc_init(&card0, &SDHCI) == 0;
    int menu = !sd;
    uint32_t started = time_ms();
    while (!menu && time_ms() - started < 3500u) {
        if (key_ready() && key() == 'R') menu = 1;
    }
    if (!menu && load_verified(0)) start_linux(0);
    for (;;) {
        info("RECOVERY MENU N=SD S=SD-secure U=UART-verified V=vendor-console\r\n");
        char choice = key();
        if (choice == 'V' && sd) vendor_console();
        if (choice == 'U' && load_verified(1)) start_linux(0);
        if ((choice == 'N' || choice == 'S') && sd && load_verified(0))
            start_linux(choice == 'S');
    }
}

int __aeabi_idiv0(int value) { fatal("division by zero\r\n"); return value; }
long long __aeabi_ldiv0(long long value) { fatal("division by zero\r\n"); return value; }
