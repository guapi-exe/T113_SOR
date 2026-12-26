"""Keep pre-kernel clocks on HOSC, including UART3 and SD; trace DDR waits on this board."""
import re

def configure(original, dest):
    arch = 'arch/arm32/mach-t113s3'
    def transform(name, func):
        source = (original / arch / name).read_text()
        out = func(source)
        assert out != source, name
        (dest / arch / name).write_text(out)
    def clock(src):
        left = src.index('void sunxi_clk_init(void)')
        right = src.index('uint32_t sunxi_clk_get_peri1x_rate()', left)
        return src[:left] + '''void sunxi_clk_init(void)
{
    /* dcxo24M drives CPU, PSI, APB0 and UART APB1 until Linux clock setup. */
    write32(T113_CCU_BASE + CCU_CPU_AXI_CFG_REG, 1);
    write32(T113_CCU_BASE + CCU_PSI_CLK_REG, 0);
    write32(T113_CCU_BASE + CCU_APB0_CLK_REG, 0);
    set_dma();
    set_mbus();
}

''' + src[right:]
    transform('sunxi_clk.c',clock)
    def uart(src):
        old = 'UART_DLL(usart->id) = div;'
        assert old in src and 'while ((UART_USR(usart->id) & UART_USR_BUSY) == 1)' in src
        src = src.replace(old, old+'\n\tUART_IER(usart->id) = 0; /* DLAB selects DLH here. */')
        src = src.replace('UART_FCR(usart->id) = 0x00000001;', 'UART_FCR(usart->id) = 7;')
        # TX logging may wait briefly for TX but must never wait indefinitely for RX-idle.
        left = src.index('\twhile ((UART_USR(usart->id) & UART_USR_TFNF) == 0)')
        right = src.index('\n}',left)
        return src[:left]+'''    for (unsigned int remaining = 100000; remaining; --remaining) {
        if (UART_USR(usart->id) & UART_USR_TFNF) {
            UART_THR(usart->id) = c;
            return;
        }
    }'''+src[right:]
    transform('sunxi_usart.c',uart)
    def sdc(src):
        old='if (hz < 1000000) {'
        assert src.count(old)==1
        return src.replace(old,'''/* The controller has a fixed divide-by-two after the clock mux. */
    if (hz > 12000000)
        hz = 12000000;
    '''+old)
    transform('sunxi_sdhci.c',sdc)
    board=(original/'board.c').read_text()
    assert '.clock_wanted = MMC_CLK_50M,' in board
    (dest/'board.c').write_text(board.replace('.clock_wanted = MMC_CLK_50M,','.clock_wanted = MMC_CLK_25M,'))
    def dram(src):
        pos=src.index('static int ccu_set_pll_ddr_clk')
        src=src[:pos]+'''static void tf_wait_ddr(unsigned int addr, unsigned int mask, unsigned int expected)
{
    unsigned int spins = 0;
    while ((readl(addr) & mask) != expected) {
        if (++spins == (1u << 20)) {
            info("T113_TF_DDR_WAIT addr=%08x value=%08x mask=%08x expect=%08x\\r\\n",
                 addr, readl(addr), mask, expected);
            spins = 0;
        }
    }
}

'''+src[pos:]
        pat=(r'while \(\(readl\(\(([A-Z_0-9 +]+)\)\) & (0x[0-9a-f]+)\) '
             r'(==|!=) (0x[0-9a-f]+|0)\) \{\s*;?\s*\}')
        def wait(m):
            addr,mask,op,v=m.groups()
            if op=='==':
                assert v=='0' and int(mask,16).bit_count()==1
                v=mask
            return f'tf_wait_ddr({addr}, {mask}, {v});'
        src,n=re.subn(pat,wait,src)
        assert n==7,n
        key='// wait for PLL to lock'
        assert src.count(key)==1
        src=src.replace(key, r'info("T113_TF_DDR_PLL request=%u MHz\r\n", clk);'+'\n\t'+key)
        key='// enable PLL output'
        return src.replace(key,r'info("T113_TF_DDR_PLL_LOCKED\r\n");'+'\n\t'+key)
    transform('dram.c',dram)
