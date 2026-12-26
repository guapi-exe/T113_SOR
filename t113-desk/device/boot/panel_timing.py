"""DSC iPad34 panel, sun8iw20 lowlevel_v2x, video RGB565 on four lanes.

Horizontal blanking only. The physical PLL is 816/4 MHz. The Tina timing
helper uses the requested 205 MHz for its DE start-delay calculation.
"""
from dataclasses import dataclass


# Parity groups from Tina de_dsi.c:dsi_ecc_pro (D0..23, P0..5).
PARITY = (0xf12cb7, 0xf2555b, 0x749a6d, 0xb8e38e, 0xdf03f0, 0xeffc00)


def blank_packet(size):
    header = 0x19 | (size << 8)
    ecc = sum(((mask & header).bit_count() & 1) << i for i, mask in enumerate(PARITY))
    crc = 0xffff
    for _ in range(size * 8):
        crc = (crc >> 1) ^ (0x8408 if crc & 1 else 0)
    return header | (ecc << 24), crc << 16


@dataclass(frozen=True)
class Timing:
    ht: int
    vt = 1549
    pixels = 204_000_000
    width = 2048
    height = 1536
    hbp = 10  # Includes HSync.
    hsync = 5

    @property
    def hz(self):
        return self.pixels / (self.ht * self.vt)

    def registers(self):
        if self.ht not in (2208, 2195):
            raise ValueError('Unknown DSC horizontal timing')
        fp = self.ht - self.width - self.hbp
        hblk = (self.ht - self.hsync) * 2 - 10
        hbp_bytes = (self.hbp - self.hsync) * 2 - 6
        hfp_bytes = hblk - (self.width * 2 + 6) - (hbp_bytes + 6)
        vblank = 4 - (self.ht * 2 * self.vt - (6 + hblk)) % 4
        start = (self.vt - self.height - 9) * self.ht * 300 // 205 // 8
        regs = dict(TCON_TRI0=((self.ht-self.width-40) << 16) | (self.width-1),
                    TCON_TRI2=(start << 16) | 10, DSI_DRQ=0x10000000 | ((fp-20)//2),
                    LT_HT_LO=self.ht & 255, LT_HFP_LO=fp)
        for name, size in [('HFP', hfp_bytes), ('HBLK', hblk), ('VBLK', vblank)]:
            regs['DSI_'+name], regs['DSI_'+name+'_CRC'] = blank_packet(size)
        return regs


def panel_for_build(panel60):
    # Captured with the stock driver on the DSC. Validate before generating
    # either mode, including the CRC of each padded blanking packet.
    stock = Timing(2208)
    if stock.registers() != dict(TCON_TRI0=0x007807ff, TCON_TRI2=0x064f000a,
            DSI_DRQ=0x10000041, LT_HT_LO=160, LT_HFP_LO=150,
            DSI_HFP=0x0b011c19, DSI_HFP_CRC=0x06350000,
            DSI_HBLK=0x1b112c19, DSI_HBLK_CRC=0x7a0b0000,
            DSI_VBLK=0x06000219, DSI_VBLK_CRC=0xf0b80000):
        raise ValueError('Timing no longer reproduces the original DSC register dump')
    return Timing(round(stock.pixels / 60 / stock.vt)) if panel60 else stock


if __name__ == '__main__':
    for test in [False, True]:
        mode = panel_for_build(test)
        print(mode.ht, mode.vt, mode.hz, {k: hex(v) for k,v in mode.registers().items()})
