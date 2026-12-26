/*
 * Copyright(c) Jianjun Jiang <8192542@qq.com>
 * Mobile phone: +86-18665388956
 * QQ: 8192542
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "xnes.h"

extern void xnes_mapper0_init(struct xnes_cartridge_t * c);
extern void xnes_mapper1_init(struct xnes_cartridge_t * c);
extern void xnes_mapper2_init(struct xnes_cartridge_t * c);
extern void xnes_mapper3_init(struct xnes_cartridge_t * c);
extern void xnes_mapper4_init(struct xnes_cartridge_t * c);
extern void xnes_mapper7_init(struct xnes_cartridge_t * c);
extern void xnes_mapper15_init(struct xnes_cartridge_t * c);
extern void xnes_mapper66_init(struct xnes_cartridge_t * c);
extern void xnes_mapper79_init(struct xnes_cartridge_t * c);
extern void xnes_mapper87_init(struct xnes_cartridge_t * c);
extern void xnes_mapper113_init(struct xnes_cartridge_t * c);
extern void xnes_mapper140_init(struct xnes_cartridge_t * c);
extern void xnes_mapper177_init(struct xnes_cartridge_t * c);
extern void xnes_mapper225_init(struct xnes_cartridge_t * c);
extern void xnes_mapper241_init(struct xnes_cartridge_t * c);

static int xnes_cartridge_mapper_init(struct xnes_cartridge_t * c)
{
	if(c)
	{
		switch(c->mapper_number)
		{
		case 0:
			xnes_mapper0_init(c);
			return 1;
		case 1:
			xnes_mapper1_init(c);
			return 1;
		case 2:
			xnes_mapper2_init(c);
			return 1;
		case 3:
			xnes_mapper3_init(c);
			return 1;
		case 4:
			xnes_mapper4_init(c);
			return 1;
		case 7:
			xnes_mapper7_init(c);
			return 1;
		case 15:
			xnes_mapper15_init(c);
			return 1;
		case 66:
			xnes_mapper66_init(c);
			return 1;
		case 79:
			xnes_mapper79_init(c);
			return 1;
		case 87:
			xnes_mapper87_init(c);
			return 1;
		case 113:
			xnes_mapper113_init(c);
			return 1;
		case 140:
			xnes_mapper140_init(c);
			return 1;
		case 177:
			xnes_mapper177_init(c);
			return 1;
		case 225:
			xnes_mapper225_init(c);
			return 1;
		case 241:
			xnes_mapper241_init(c);
			return 1;
		default:
			break;
		}
	}
	return 0;
}

struct xnes_cartridge_t * xnes_cartridge_alloc(const void * buf, size_t len, struct xnes_ctx_t * ctx)
{
	uint8_t * p;

	if(!buf || len <= 16)
		return NULL;

	p = (uint8_t *)buf;
	if((p[0] != 'N') || (p[1] != 'E') || (p[2] != 'S') || (p[3] != 0x1a))
		return NULL;

	struct xnes_cartridge_t * c = xnes_malloc(sizeof(struct xnes_cartridge_t));
	if(!c)
		return NULL;

	xnes_memset(c, 0, sizeof(struct xnes_cartridge_t));
	xnes_memcpy(&c->header, buf, 16);
	c->ctx = ctx;

    /* DSC accepts NTSC iNES only. CHR RAM has no payload in the file. */
    c->mapper_number = (p[7] & 0xf0) | (p[6] >> 4);
    c->mirror = p[6]&1 ? XNES_CARTRIDGE_MIRROR_VERTICAL : XNES_CARTRIDGE_MIRROR_HORIZONTAL;
    c->prg_rom_size = (uint32_t)p[4]*16384;
    uint32_t chr_bytes = (uint32_t)p[5]*8192;
    if(!c->prg_rom_size || (p[6]&12) || (p[7]&15) || (p[9]&1) ||
       len != 16u + c->prg_rom_size + chr_bytes){ xnes_free(c); return NULL; }
    c->chr_rom_size = chr_bytes ? chr_bytes : 8192;
    c->prg_rom = xnes_malloc(c->prg_rom_size);
    c->chr_rom = xnes_malloc(c->chr_rom_size);
    if(!c->prg_rom || !c->chr_rom){ xnes_cartridge_free(c); return NULL; }
    xnes_memcpy(c->prg_rom,p+16,c->prg_rom_size);
    if(chr_bytes) xnes_memcpy(c->chr_rom,p+16+c->prg_rom_size,chr_bytes);
    else xnes_memset(c->chr_rom,0,c->chr_rom_size);
    c->timing = XNES_CARTRIDGE_TIMING_NTSC;
    c->cpu_rate = c->cpu_rate_adjusted = 1789773;
    c->cpu_period_adjusted = 559;
    if(!xnes_cartridge_mapper_init(c)){ xnes_cartridge_free(c); return NULL; }
	return c;
}

void xnes_cartridge_free(struct xnes_cartridge_t * c)
{
	if(c)
	{
		if(c->trainer)
			xnes_free(c->trainer);
		if(c->prg_rom)
			xnes_free(c->prg_rom);
		if(c->chr_rom)
			xnes_free(c->chr_rom);
		if(c->prg_ram)
			xnes_free(c->prg_ram);
		if(c->chr_ram)
			xnes_free(c->chr_ram);
		xnes_free(c);
	}
}

uint8_t xnes_cartridge_mapper_cpu_read(struct xnes_ctx_t * ctx, uint16_t addr)
{
	return ctx->cartridge->mapper.cpu_read(ctx, addr);
}

void xnes_cartridge_mapper_cpu_write(struct xnes_ctx_t * ctx, uint16_t addr, uint8_t val)
{
	ctx->cartridge->mapper.cpu_write(ctx, addr, val);
}

uint8_t xnes_cartridge_mapper_ppu_read(struct xnes_ctx_t * ctx, uint16_t addr)
{
	return ctx->cartridge->mapper.ppu_read(ctx, addr);
}

void xnes_cartridge_mapper_ppu_write(struct xnes_ctx_t * ctx, uint16_t addr, uint8_t val)
{
	ctx->cartridge->mapper.ppu_write(ctx, addr, val);
}

void xnes_cartridge_mapper_apu_step(struct xnes_ctx_t * ctx)
{
	if(ctx->cartridge->mapper.apu_step)
		ctx->cartridge->mapper.apu_step(ctx);
}

void xnes_cartridge_mapper_ppu_step(struct xnes_ctx_t * ctx)
{
	if(ctx->cartridge->mapper.ppu_step)
		ctx->cartridge->mapper.ppu_step(ctx);
}
