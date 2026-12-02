// SPDX-License-Identifier: GPL-2.0-only
#include <linux/atomic.h>
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define WIDTH 256
#define HEIGHT 128
#define HBLANK 64
#define VBLANK 32
#define FB_SIZE (WIDTH * HEIGHT * sizeof(u32))

#define DISP_INT_CLR 0x20
#define DISP_INT_CONFIG 0x24
#define DISP_IRQ_CLEAR BIT(13)
#define DISP_IRQ_BITS GENMASK(24, 22)
#define DISP_IRQ_MASK BIT(24)
#define DISP_ROUTE 0x60
#define DISP_DPI_TIMING 0x64
#define DISP_ROUTE_MASK (GENMASK(9, 8) | GENMASK(7, 4))
#define DISP_ROUTE_TSRC_RGB FIELD_PREP(GENMASK(9, 8), 2)

#define MM_DP_CLOCK 0x08
#define DP_CLOCK_MASK (GENMASK(23, 20) | BIT(17) | BIT(16))
#define DP_CLOCK_XCLK_DIV4 (FIELD_PREP(GENMASK(23, 20), 3) | BIT(17) | BIT(16))
#define MM_RESET 0x48
#define RESET_DP_TSRC BIT(3)

#define TSRC_CONFIG 0x00
#define TSRC_ENABLE BIT(0)
#define TSRC_AXI_ENABLE BIT(1)
#define TSRC_XRGB8888 ((3 << 16) | (2 << 20) | (1 << 22))
#define TSRC_H 0x04
#define TSRC_V 0x08
#define TSRC_AXI 0x20
#define TSRC_BURST_INCR16 3
#define TSRC_CLEAR_DRAIN BIT(4)
#define TSRC_ADDR 0x24
#define TSRC_BURSTS 0x28
#define TSRC_STATUS 0x2c
#define TSRC_AXI_IDLE BIT(8)
#define TSRC_DRAIN_ERROR BIT(7)
#define TSRC_PREFETCH 0x34
#define TSRC_WAIT 0x38
#define TSRC_SIZE(active, blank) (((blank) - 1) << 16 | ((active) + (blank) - 1))

#define DSI_CONFIG 0x00
#define DSI_HSTX_ENABLE BIT(0)
#define DSI_HSTX 0x0c
#define DSI_STATUS 0x10
#define DSI_MASK 0x14
#define DSI_CLEAR 0x18
#define DSI_ENABLE 0x1c
#define DSI_ERROR GENMASK(13, 9)
#define DSI_PHY 0x80
#define PHY_ENABLE (BIT(31) | BIT(8) | BIT(0))
#define PHY_CLOCK_HS BIT(1)
#define PHY_CLOCK_STOP BIT(4)
#define PHY_DATA_STOP BIT(12)

struct probe_state {
	void __iomem *misc;
	atomic_t frames;
};

static const u32 misc_regs[] = { DISP_INT_CONFIG, DISP_ROUTE, DISP_DPI_TIMING };
static const u32 tsrc_regs[] = {
	TSRC_CONFIG, TSRC_H, TSRC_V, TSRC_AXI, TSRC_ADDR, TSRC_BURSTS,
	TSRC_PREFETCH, TSRC_WAIT,
};
static const u32 dsi_regs[] = { DSI_CONFIG, DSI_HSTX, DSI_MASK, DSI_ENABLE, DSI_PHY };

static irqreturn_t frame_irq(int irq, void *data)
{
	struct probe_state *probe = data;

	writel(DISP_IRQ_CLEAR, probe->misc + DISP_INT_CLR);
	atomic_inc(&probe->frames);
	return IRQ_HANDLED;
}

static void save_regs(void __iomem *base, const u32 *regs, u32 *values, size_t count)
{
	size_t i;

	for (i = 0; i < count; i++)
		values[i] = readl(base + regs[i]);
}

static void restore_regs(void __iomem *base, const u32 *regs, const u32 *values,
			 size_t count)
{
	while (count--) {
		writel(values[count], base + regs[count]);
	}
}

static void stop_tsrc(void __iomem *tsrc, void __iomem *mm)
{
	u32 value;

	writel(0, tsrc + TSRC_CONFIG);
	if (readl_poll_timeout(tsrc + TSRC_STATUS, value,
			       value & TSRC_AXI_IDLE, 10, 10000)) {
		value = readl(mm + MM_RESET);
		writel(value | RESET_DP_TSRC, mm + MM_RESET);
		udelay(2);
		writel(value & ~RESET_DP_TSRC, mm + MM_RESET);
	}
}

static int video_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct probe_state *probe;
	void __iomem *tsrc, *dsi, *mm, *glb;
	u32 saved_misc[ARRAY_SIZE(misc_regs)], saved_tsrc[ARRAY_SIZE(tsrc_regs)];
	u32 saved_dsi[ARRAY_SIZE(dsi_regs)], saved_clock, state, config;
	unsigned int i;
	bool rejected_wrong_width = false, stable = false;
	dma_addr_t address;
	struct clk *clock;
	u32 *frame;
	int ret, irq;

	probe = devm_kzalloc(dev, sizeof(*probe), GFP_KERNEL);
	if (!probe)
		return -ENOMEM;
	atomic_set(&probe->frames, 0);
	probe->misc = devm_ioremap(dev, 0x30010000, 0x100);
	tsrc = devm_ioremap(dev, 0x30012900, 0x100);
	dsi = devm_ioremap(dev, 0x3001a100, 0x100);
	mm = devm_ioremap(dev, 0x30007000, 0x100);
	glb = devm_ioremap(dev, 0x20000000, 0x1000);
	if (!probe->misc || !tsrc || !dsi || !mm || !glb)
		return -ENOMEM;

	if (readl(tsrc + TSRC_CONFIG) & TSRC_ENABLE ||
	    readl(dsi + DSI_CONFIG) & DSI_HSTX_ENABLE ||
	    readl(dsi + DSI_PHY) & BIT(31))
		return -EBUSY;

	clock = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clock))
		return PTR_ERR(clock);

	/* The fixed test timing assumes XCLK / 4 and the boot MIPI PLL. */
	if (clk_get_rate(clock) != 40000000 ||
	    (readl(glb + 0x7a4) & GENMASK(9, 7)) ||
	    (readl(glb + 0x7a8) & GENMASK(18, 0)) != 0x38400)
		return dev_err_probe(dev, -EINVAL, "unexpected clock setup\n");

	ret = dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	frame = dmam_alloc_coherent(dev, FB_SIZE, &address, GFP_KERNEL);
	if (!frame)
		return -ENOMEM;
	for (i = 0; i < WIDTH * HEIGHT; i++)
		frame[i] = ((i % WIDTH) << 16) | ((i / WIDTH) << 9) | ((i & 0x10) ? 0xff : 0);
	dma_wmb();

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	save_regs(probe->misc, misc_regs, saved_misc, ARRAY_SIZE(misc_regs));
	save_regs(tsrc, tsrc_regs, saved_tsrc, ARRAY_SIZE(tsrc_regs));
	save_regs(dsi, dsi_regs, saved_dsi, ARRAY_SIZE(dsi_regs));
	saved_clock = readl(mm + MM_DP_CLOCK);
	writel(saved_misc[0] | DISP_IRQ_MASK, probe->misc + DISP_INT_CONFIG);
	writel(DISP_IRQ_CLEAR, probe->misc + DISP_INT_CLR);
	ret = devm_request_irq(dev, irq, frame_irq, 0, dev_name(dev), probe);
	if (ret) {
		writel(saved_misc[0], probe->misc + DISP_INT_CONFIG);
		return ret;
	}

	dev_info(dev, "TSRC1 DMA %pad, pixel clock %lu Hz, PLL cfg5=%08x cfg6=%08x\n",
		 &address, clk_get_rate(clock) / 4, readl(glb + 0x7a4),
		 readl(glb + 0x7a8));
	writel((saved_clock & ~DP_CLOCK_MASK) | DP_CLOCK_XCLK_DIV4, mm + MM_DP_CLOCK);
	writel((saved_misc[1] & ~DISP_ROUTE_MASK) | DISP_ROUTE_TSRC_RGB,
	       probe->misc + DISP_ROUTE);
	writel(8 | (16 << 8) | (4 << 16) | (8 << 24),
	       probe->misc + DISP_DPI_TIMING);
	writel(saved_misc[0] & ~DISP_IRQ_BITS, probe->misc + DISP_INT_CONFIG);

	writel(TSRC_SIZE(WIDTH, HBLANK), tsrc + TSRC_H);
	writel(TSRC_SIZE(HEIGHT, VBLANK), tsrc + TSRC_V);
	writel(TSRC_BURST_INCR16 | TSRC_CLEAR_DRAIN, tsrc + TSRC_AXI);
	writel(TSRC_BURST_INCR16, tsrc + TSRC_AXI);
	writel(lower_32_bits(address), tsrc + TSRC_ADDR);
	writel(FB_SIZE / 128, tsrc + TSRC_BURSTS);
	writel(0, tsrc + TSRC_PREFETCH);
	writel(0, tsrc + TSRC_WAIT);

	writel(GENMASK(13, 0), dsi + DSI_MASK);
	writel(DSI_ERROR, dsi + DSI_ENABLE);
	writel(PHY_ENABLE, dsi + DSI_PHY);
	ret = readl_poll_timeout(dsi + DSI_PHY, state,
				 (state & (PHY_CLOCK_STOP | PHY_DATA_STOP)) ==
				 (PHY_CLOCK_STOP | PHY_DATA_STOP), 10, 20000);
	if (ret)
		goto finish;
	writel(PHY_ENABLE | PHY_CLOCK_HS, dsi + DSI_PHY);
	ret = readl_poll_timeout(dsi + DSI_PHY, state, !(state & PHY_CLOCK_STOP), 10, 20000);
	if (ret)
		goto finish;

	config = (4 << 24) | (8 << 16) | (0x3e << 8) | BIT(4);
	for (i = 0; i < 2; i++) {
		/* ceil(256 * (1 - 30 MB/s / 187.5 MB/s)) */
		unsigned int threshold = 216;
		unsigned int width = i ? WIDTH : WIDTH + 4;
		unsigned int frames;
		u32 errors, dma;

		atomic_set(&probe->frames, 0);
		writel(DSI_ERROR, dsi + DSI_CLEAR);
		writel((threshold << 16) | width, dsi + DSI_HSTX);
		writel(config | DSI_HSTX_ENABLE, dsi + DSI_CONFIG);
		writel(TSRC_XRGB8888 | TSRC_AXI_ENABLE | TSRC_ENABLE, tsrc + TSRC_CONFIG);
		msleep(i ? 10000 : 200);
		frames = atomic_read(&probe->frames);
		errors = readl(dsi + DSI_STATUS) & DSI_ERROR;
		dma = readl(tsrc + TSRC_STATUS);
		dev_info(dev, "width=%u threshold=%u frames=%u DSI errors=%#x DMA status=%#x PHY=%#x\n",
			 width, threshold, frames, errors, dma, readl(dsi + DSI_PHY));
		if (i)
			stable = frames >= 1900 && !errors && !(dma & TSRC_DRAIN_ERROR);
		else
			rejected_wrong_width = frames && (errors & BIT(11));
		stop_tsrc(tsrc, mm);
		writel(config, dsi + DSI_CONFIG);
	}
	dev_info(dev, "wrong width detected=%d stable 10s run=%d\n",
		 rejected_wrong_width, stable);
	ret = rejected_wrong_width && stable ? 0 : -EIO;
finish:
	stop_tsrc(tsrc, mm);
	writel(0, dsi + DSI_CONFIG);
	writel(0, dsi + DSI_PHY);
	writel(saved_misc[0] | DISP_IRQ_MASK, probe->misc + DISP_INT_CONFIG);
	writel(DISP_IRQ_CLEAR, probe->misc + DISP_INT_CLR);
	synchronize_irq(irq);
	restore_regs(tsrc, tsrc_regs, saved_tsrc, ARRAY_SIZE(tsrc_regs));
	restore_regs(dsi, dsi_regs, saved_dsi, ARRAY_SIZE(dsi_regs));
	restore_regs(probe->misc, misc_regs, saved_misc, ARRAY_SIZE(misc_regs));
	writel(saved_clock, mm + MM_DP_CLOCK);
	return ret;
}

static const struct of_device_id video_match[] = {
	{ .compatible = "test,bl808-dsi-video" },
	{ }
};
MODULE_DEVICE_TABLE(of, video_match);

static struct platform_driver video_driver = {
	.probe = video_probe,
	.driver = {
		.name = "bl808-dsi-video-probe",
		.of_match_table = video_match,
	},
};
module_platform_driver(video_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Temporary headless BL808 DSI video probe");
