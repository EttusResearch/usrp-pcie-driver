// SPDX-License-Identifier: GPL-2.0
/*
 * NIB310RIO
 *
 * Copyright (c) 2026 National Instruments
 *
 */

/*
This driver is based on the open source nirio driver which can be found here:
https://github.com/EttusResearch/meta-ettus/blob/kirkstone/meta-ettus-bsp/recipes-kernel/linux/linux-x4xx/0030-misc-add-nirio-driver.patch
*/

#include <linux/cdev.h>
#include <linux/version.h>
#include <linux/circ_buf.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/interrupt.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/pagemap.h>
#include <linux/pci.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include "nib310rio.h"

#define DRV_NAME "nib310rio"
#define SCATTERLIST_MAX_SEGMENT (UINT_MAX & PAGE_MASK)

static DEFINE_IDA(dev_nrs);
static DEFINE_IDA(dev_minors);
static int nib310rio_major;
struct class *nib310rio_class;
struct nib310rio_fifo;

// Registers to access the DMA Comm Ifc.
#define LVFPGA_DMA_CR (0x0)
#define LVFPGA_DMA_SR (0x4)
#define LVFPGA_DMA_GRANT (0x8)

#define LVFPGA_DMA_FLUSH_TIMEOUT_MS (2000)
#define LVFPGA_DMA_FLUSH_POLL_INTERVAL_US (1000)

#define LVFPGA_DMA_CR_ENABLE BIT(1)
#define LVFPGA_DMA_CR_DISABLE_W_FLUSH BIT(3)
#define LVFPGA_DMA_CR_CLEAR BIT(4)

#define LVFPGA_DMA_SR_DISABLE BIT(1)

#define FIXED_LOGIC_DMA_COMM_IFC_BAR_OFFSET 0x70000
#define FIXED_LOGIC_DMA_COMM_IFC_STREAM0_OFFSET 0xF800

#define INCH_SIGNATURE 0xC0107AD0
#define INCH_MAX_DMA_CHANNELS 64

#define INCH_ID (0x00)
#define INCH_COREDR (0x0C)
#define INCH_DMABASE (0x1C)
#define INCH_IMR (0x5C)
#define INCH_ISR (0x60)
#define INCH_VISR (0x68)
#define INCH_IOFIFOCR (0x90)

#define INCH_IMR_CLR_IO0_IE BIT(8)
#define INCH_IMR_SET_IO0_IE BIT(9)
#define INCH_IMR_CLR_IO1_IE BIT(10)
#define INCH_IMR_SET_IO1_IE BIT(11)
#define INCH_IMR_CLR_CPU_IE BIT(30)
#define INCH_IMR_SET_CPU_IE BIT(31)

#define INCH_ISR_IO0 BIT(9)
#define INCH_ISR_IO1 BIT(11)
#define INCH_ISR_DMA BIT(28)
#define INCH_ISR_EXT BIT(29)
#define INCH_ISR_MORE_PENDING BIT(30)
#define INCH_ISR_PENDING BIT(31)

#define INCH_DMA_BR (0x40)
#define INCH_DMA_LAR (0x48)
#define INCH_DMA_LSR (0x50)
#define INCH_DMA_CR (0x54)
#define INCH_DMA_OR (0x58)
#define INCH_DMA_SR (0x60)
#define INCH_DMA_TTCCR (0x90)
#define INCH_DMA_TTCSR (0xA0)

#define INCH_DMA_CR_LINK_CHAIN BIT(1)
#define INCH_DMA_CR_NOTIFY_TC BIT(25)

#define INCH_DMA_OR_START BIT(0)
#define INCH_DMA_OR_STOP BIT(1)
#define INCH_DMA_OR_CLRTTC BIT(2)
#define INCH_DMA_OR_ARM_TC BIT(25)

#define INCH_DMA_SR_STREAM_MASK (0xFFF)
#define INCH_DMA_SR_READY BIT(14)
#define INCH_DMA_SR_DONE BIT(15)
#define INCH_DMA_SR_TC BIT(25)

#define INCH_DMA_BAR (0x10)
#define INCH_DMA_BSR (0x18)
#define INCH_DMA_MAR (0x38)
#define INCH_DMA_VSR (0x68)
#define INCH_DMA_MSR (0x70)
#define INCH_DMA_TTCLR (0xA8)

#define INCH_DMA_CR_NORMAL BIT(0)

#define TRACE 1

struct inch_dma;

/**
 * struct inch - InChWORM device struct
 *
 * @lock:		lock for remaining members
 * @dev:		dma capable device
 * @link_size:		maximum link size in bytes
 * @dma_space:		address space per DMA channel
 * @num_dma_channels:	number of DMA channels implemented
 *
 * @regs:		base inchworm regs
 * @dma_base:		inchworm dma regs
 *
 * @dma_channel:	the dma channels
 *
 * @irq:		irq number
 * @inch_io_irq:	io irq handlers and private data
 */
struct inch {
	struct mutex lock;

	struct device *dev;
	unsigned int link_size;
	unsigned int dma_space;
	unsigned int num_dma_channels;

	void __iomem *regs;
	void __iomem *dma_base;

	struct inch_dma *dma_channel[INCH_MAX_DMA_CHANNELS];

	int irq;
	struct inch_io_irq {
		void (*handler)(int, void *);
		void *priv;
	} io_irqs[2];
};

/**
 * struct inch_dma - InChWORM DMA channel
 *
 * @lock:		lock for this channel
 * @dev:		dma capable device node
 * @channel:		the number of this channel
 * @link_size:		maximum link size in bytes
 * @sgl_per_link:	number of sgl entries per link
 * @regs:		registers for this channel
 *
 * The following members are set by inch_dma_configure:
 * @cr:			control register value
 * @direction:		dma transfer direction
 * @dma_addr:		address of buffer or first link
 * @dma_sz:		size of buffer or first link
 *
 * The following members are only used for link chaining:
 * @link_pages:		pages for holding the links
 * @num_link_pages:	size of above
 * @link_sgt:		sgt for the links
 *
 * @irq:		interrupt
 * @xfer_count:		completion for total count interrupt
 */
struct inch_dma {
	struct mutex lock;

	struct device *dev;
	unsigned int channel;
	unsigned int link_size;
	unsigned int sgl_per_link;
	void __iomem *regs;

	u32 cr;
	enum dma_data_direction direction;
	dma_addr_t dma_addr;
	unsigned int dma_sz;

	struct page **link_pages;
	unsigned int num_link_pages;
	struct sg_table link_sgt;

	struct completion xfer_count;
};

/**
 * struct nib310rio_dev - represents a RIO device
 *
 * @dev:		device
 * @cdev:		cdev
 * @dev_id:		the device id, assigned sequentially
 *
 * @regs:		complete address space
 *
 * @signature_offset:	offset of signature reg
 * @control_offset:	offset of control reg
 * @reset_offset:	offset of reset reg
 *
 * @fpga_lock:		lock for fpga accesses
 *
 * @inch:		InChWORM device
 * @fifos:		list of fifos
 *
 * @lock:		lock for the following:
 * @open_count:		number of references, if negative disallow new sessions
 *
 * @irq_lock:		lock for irq_ctxs and irq registers
 * @irq_ctxs:		contexts for irqs
 */
struct nib310rio_dev {
	struct device dev;
	struct cdev cdev;
	int dev_id;

	void __iomem *regs;

	uint32_t irq_enable_offset;
	uint32_t irq_mask_offset;
	uint32_t irq_status_offset;

	struct mutex fpga_lock;

	struct inch inch;
	struct list_head fifos;

	struct mutex lock;
	int open_count;

	struct mutex irq_lock;
	struct idr irq_ctxs;
};

/**
 * struct nib310rio_irq_ctx - represents an irq context
 *
 * @filp:		the file associated with this context
 * @comp:		completion to block on
 * @irq_mask:		irqs to wait on
 * @asserted:		irqs asserted
 */
struct nib310rio_irq_ctx {
	struct file *filp;
	struct completion comp;
	uint32_t irq_mask;
	uint32_t asserted;
};

/**
 * struct nib310rio_fifo - represents a RIO FIFO
 *
 * @lock:		lock for remaining members
 * @dev:		device node for the FIFO
 * @cdev:		cdev for the FIFO
 * @node:		list node for membership in rio->fifos
 *
 * @dma:		InChWORM DMA channel for this FIFO
 *
 * @name:		        name of fifo from device tree
 * @channel:	        channel number
 * @regs:		        registers for this fifo
 * @log2_element_size:	log2(element size in bytes)
 * @host_to_target:	    true if transfer go to the device
 *
 * @is_open:		whether the fifo has been opened
 * @is_running:		whether the fifo is running
 * @is_stopping:    whether the fifo is waiting for hardware to stop
 * @stop_pending:	whether a stop request remains incomplete
 * @is_removing:	whether the fifo has been forcibly torn down
 *
 * @num_elements:	    number of elements in whole buffer
 * @elements_granted:	elemented granted to hw
 * @elements_txed:	    elements txed by hw, as of the last read of the hardware count (see __fifo_cache_transferred)
 * @elements_acquired:	elements acquired by host
 *
 * @direction:		direction of the transfer
 *
 * @dma_buf:	dma buf for the transfer
 * @attach:		attachment of dma buf
 * @table:		sgt for dma buf
 * @abort:		true if polling should be stopped
 *
 * @wait_for_elements:	function to wait for elements
 * @max_poll:		    max time to poll for elements, in ms
 */
struct nib310rio_fifo {
	struct mutex lock;
	struct device dev;
	struct cdev cdev;
	struct list_head node;

	struct inch_dma dma;

	const char *name;
	uint32_t channel;
	void __iomem *regs;
	uint32_t log2_element_size;
	bool host_to_target;

	bool is_open;
	bool is_running;
	bool is_stopping;
	bool stop_pending;
	bool is_removing;

	uint64_t num_elements;
	uint64_t elements_granted;
	uint64_t elements_txed;
	uint64_t elements_acquired;

	enum dma_data_direction direction;

	struct dma_buf *dma_buf;
	struct dma_buf_attachment *attach;
	struct sg_table *table;

	uint32_t abort;

	int (*wait_for_elements)(struct nib310rio_fifo *, uint64_t, uint32_t);
	uint32_t max_poll;
};

#define INCH_LINK_FLAG_REUSE BIT(30)

struct inch_link {
	u32 next_link_size;
	u32 flags;
	u64 next_link_addr;
	struct {
		u32 size;
		u32 reserved;
		u64 addr;
	} ent[0];
};

static void __inch_trace_link(struct inch_dma *dma, struct inch_link *link)
{
	int i, links;

	links = (dma->link_size - sizeof(*link)) / sizeof(*link->ent);

	dev_dbg(dma->dev, "link hdr: next_link: %016llx %08x, reuse? %c\n",
		link->next_link_addr, link->next_link_size,
		link->flags & INCH_LINK_FLAG_REUSE ? 'y' : 'n');

	for (i = 0; i < links; i++) {
		if (!link->ent[i].size && !link->ent[i].addr)
			continue;

		dev_dbg(dma->dev, "  %02d: addr: %016llx size: %08x\n", i,
			link->ent[i].addr, link->ent[i].size);
	}
}

static void __inch_fill_link(struct inch_dma *dma, struct scatterlist **sg,
			     struct inch_link *last_link,
			     struct inch_link *this_link, dma_addr_t this_addr)
{
	uint32_t size;
	int i;

	for (i = 0; i < dma->sgl_per_link && *sg; i++) {
		this_link->ent[i].size = sg_dma_len(*sg);
		this_link->ent[i].addr = sg_dma_address(*sg);
		this_link->ent[i].reserved = 0;
		*sg = sg_next(*sg);
	}

	size = sizeof(*this_link) + i * sizeof(*this_link->ent);

	last_link->next_link_size = size;
	last_link->next_link_addr = this_addr;
	last_link->flags = 0;
}

#if TRACE
static void __inch_dma_trace(struct inch_dma *dma, const char *str)
{
	uint32_t reg;

	dev_dbg(dma->dev, "InChWORM Channel %u: %s\n", dma->channel, str ?: "");
	dev_dbg(dma->dev, "CHBAR: %016llx\n", readq(dma->regs + INCH_DMA_BAR));
	dev_dbg(dma->dev, "CHBSR: %016llx\n", readq(dma->regs + INCH_DMA_BSR));
	dev_dbg(dma->dev, "CHMAR: %016llx\n", readq(dma->regs + INCH_DMA_MAR));
	dev_dbg(dma->dev, "CHBR:  %016llx\n", readq(dma->regs + INCH_DMA_BR));
	dev_dbg(dma->dev, "CHLAR: %016llx\n", readq(dma->regs + INCH_DMA_LAR));
	dev_dbg(dma->dev, "CHLSR: %08x\n", readl(dma->regs + INCH_DMA_LSR));

	reg = readl(dma->regs + INCH_DMA_CR);
	dev_dbg(dma->dev, "CHCR:  %08x, mode: %u\n", reg, reg & 0x3);

	reg = readl(dma->regs + INCH_DMA_OR);
	dev_dbg(dma->dev, "CHOR:  %08x, start: %u, stop: %u\n", reg,
		!!(reg & BIT(0)), !!(reg & BIT(1)));

	reg = readl(dma->regs + INCH_DMA_SR);
	dev_dbg(dma->dev,
		"CHSR:  %08x, stream: %u, lready: %u, done: %u, ll: %u, error: %u, tc: %u\n",
		reg, reg & 0xFFF, !!(reg & BIT(14)), !!(reg & BIT(15)),
		!!(reg & BIT(26)), !!(reg & BIT(27)), !!(reg & BIT(25)));

	dev_dbg(dma->dev, "CHMSR: %016llx\n", readq(dma->regs + INCH_DMA_MSR));
	dev_dbg(dma->dev, "CHTTC: %016llx\n",
		readq(dma->regs + INCH_DMA_TTCSR));
}
#endif

static int inch_request_io_irq(struct inch *inch, int which,
			       void (*handler)(int, void *), void *priv)
{
	struct inch_io_irq *io_irq;

	if (which > ARRAY_SIZE(inch->io_irqs))
		return -EINVAL;

	io_irq = inch->io_irqs + which;

	if (io_irq->handler)
		return -EINVAL;

	io_irq->handler = handler;
	io_irq->priv = priv;

	writel(which ? INCH_IMR_SET_IO1_IE : INCH_IMR_SET_IO0_IE,
	       inch->regs + INCH_IMR);

	return 0;
}

static void inch_enable_interrupts(struct inch *inch)
{
	readl(inch->regs + INCH_IMR);
	writel(INCH_IMR_SET_CPU_IE, inch->regs + INCH_IMR);
}

static void inch_disable_interrupts(struct inch *inch)
{
	writel(INCH_IMR_CLR_CPU_IE, inch->regs + INCH_IMR);
	readl(inch->regs + INCH_IMR);
}

static void inch_dma_interrupt(struct inch_dma *dma, uint32_t sr)
{
	if (sr & INCH_DMA_SR_TC)
		complete(&dma->xfer_count);
}

static irqreturn_t inch_irq(int irq, void *priv)
{
	struct inch *inch = priv;
	uint32_t isr;

	isr = readl(inch->regs + INCH_ISR);
	if (!(isr & INCH_ISR_PENDING))
		return IRQ_NONE;

	inch_disable_interrupts(inch);

	return IRQ_WAKE_THREAD;
}

static irqreturn_t inch_threaded_irq(int irq, void *priv)
{
	struct inch *inch = priv;
	struct inch_io_irq *io_irq;
	uint32_t visr, chan;

	do {
		visr = readl(inch->regs + INCH_VISR);

		if (visr & INCH_ISR_DMA) {
			chan = visr & INCH_DMA_SR_STREAM_MASK;
			if (chan < INCH_MAX_DMA_CHANNELS)
				inch_dma_interrupt(inch->dma_channel[chan],
						   visr);
		} else if (visr & INCH_ISR_EXT) {
			if (visr & INCH_ISR_IO0) {
				io_irq = inch->io_irqs + 0;
				if (io_irq->handler)
					io_irq->handler(0, io_irq->priv);
			}

			if (visr & INCH_ISR_IO1) {
				io_irq = inch->io_irqs + 1;
				if (io_irq->handler)
					io_irq->handler(1, io_irq->priv);
			}
		}
	} while (visr & INCH_ISR_MORE_PENDING);

	inch_enable_interrupts(inch);

	return IRQ_HANDLED;
}

static int inch_init(struct inch *inch, struct device *dev, void __iomem *regs,
		     int irq)
{
	int err, i;
	uint32_t val;
	bool dma64;
	void __iomem *dma_base;

	dev_info(dev, "inch_init()\n");

	mutex_init(&inch->lock);
	inch->dev = dev;
	inch->regs = regs;

	if (readl(inch->regs + INCH_ID) != INCH_SIGNATURE) {
		dev_err(dev, "InCh signature invalid!\n");
		return -ENODEV;
	}

	val = readl(inch->regs + INCH_COREDR);
	dev_info(dev, "INCH_COREDR: 0x%08X\n", val);

	dma64 = val & BIT(5);
	inch->link_size = 1UL << ((val >> 12) & 0xF);
	inch->dma_space = 1UL << ((val >> 16) & 0xF);
	inch->num_dma_channels = 1UL << ((val >> 20) & 0xF);

	dev_info(dev, "InCh: channels: %u, %u-bit, link_sz: %u\n",
		 inch->num_dma_channels, dma64 ? 64 : 32, inch->link_size);

	err = dma_set_mask(dev, dma64 ? DMA_BIT_MASK(64) : DMA_BIT_MASK(32));
	if (err && dma64)
		err = dma_set_mask(dev, DMA_BIT_MASK(32));
	if (err) {
		dev_err(dev, "Failed to set DMA mask\n");
		return err;
	}

	dev_info(dev, "INCH_DMABASE: 0x%08X\n",
		 readl(inch->regs + INCH_DMABASE));

	inch->dma_base = inch->regs + readl(inch->regs + INCH_DMABASE);
	dma_base = inch->dma_base;
	for (i = 0; i < inch->num_dma_channels; i++) {
		writel(0, dma_base + INCH_DMA_CR);
		writel(INCH_DMA_OR_STOP, dma_base + INCH_DMA_OR);
		dma_base += inch->dma_space;
	}

	WARN_ON(inch->num_dma_channels > INCH_MAX_DMA_CHANNELS);
	if (inch->num_dma_channels > INCH_MAX_DMA_CHANNELS) {
		WARN_ON(1);
		inch->num_dma_channels = INCH_MAX_DMA_CHANNELS;
	}

	inch->irq = irq;
	err = devm_request_threaded_irq(dev, irq, inch_irq, inch_threaded_irq,
					IRQF_SHARED, dev_name(dev), inch);
	if (err)
		goto out;

	writel(0xA, inch->regs + INCH_IOFIFOCR);

	dev_info(dev, "inch_init() done\n");

out:
	return err;
}

/*
 * This function cannot be called after inchworm interrupts are enabled.
 */
static int inch_dma_init(struct inch_dma *dma, struct inch *inch, int chan)
{
	int err;

	err = mutex_lock_interruptible(&inch->lock);
	if (err)
		return err;

	if (chan > inch->num_dma_channels) {
		err = -EINVAL;
		goto err;
	}

	if (inch->dma_channel[chan]) {
		err = -EBUSY;
		goto err;
	}

	mutex_init(&dma->lock);
	init_completion(&dma->xfer_count);

	dma->dev = inch->dev;
	dma->channel = chan;
	dma->link_size = inch->link_size;
	dma->sgl_per_link = (dma->link_size - 16) / 16;
	dma->regs = inch->dma_base + chan * inch->dma_space;

	inch->dma_channel[chan] = dma;
err:
	mutex_unlock(&inch->lock);
	return err;
}

static uint64_t inch_dma_bytes_transferred(struct inch_dma *dma)
{
	return readq(dma->regs + INCH_DMA_TTCSR);
}

/*
 * Wait for transfer-count threshold in interrupt mode.
 *
 * reinit_completion() is required on every wait so a prior TC IRQ cannot
 * satisfy a later wait with stale completion state. The post-arm recheck is
 * also required: the threshold can be reached between the initial check and
 * interrupt arm, and without this recheck we can miss the event and timeout.
 */
static int inch_dma_wait_for_bytes_xfrd(struct inch_dma *dma, uint64_t cnt,
					uint32_t timeout_ms)
{
	uint64_t available;
	long wait_err;
	int err;

	err = mutex_lock_interruptible(&dma->lock);
	if (err)
		return err;

	available = inch_dma_bytes_transferred(dma);
	if (available >= cnt)
		goto out_unlock;

	/* Re-arm completion every wait to avoid stale wakeups from prior IRQs. */
	reinit_completion(&dma->xfer_count);
	writeq(cnt, dma->regs + INCH_DMA_TTCCR);
	writel(INCH_DMA_OR_ARM_TC, dma->regs + INCH_DMA_OR);
	writel(dma->cr | INCH_DMA_CR_NOTIFY_TC, dma->regs + INCH_DMA_CR);

	/* Close race: threshold can be reached between check and interrupt arm. */
	available = inch_dma_bytes_transferred(dma);
	if (available >= cnt) {
		writel(dma->cr, dma->regs + INCH_DMA_CR);
		goto out_unlock;
	}

	mutex_unlock(&dma->lock);

	if (timeout_ms == 0xFFFFFFFFU)
		wait_err = wait_for_completion_interruptible(&dma->xfer_count);
	else
		wait_err = wait_for_completion_io_timeout(
			&dma->xfer_count, msecs_to_jiffies(timeout_ms));

	mutex_lock(&dma->lock);
	writel(dma->cr, dma->regs + INCH_DMA_CR);
	mutex_unlock(&dma->lock);

	if (wait_err < 0)
		return wait_err;

	available = inch_dma_bytes_transferred(dma);
	if (available < cnt)
		return -ETIMEDOUT;

	return 0;

out_unlock:
	mutex_unlock(&dma->lock);
	return 0;
}

static int __inch_wait_for_stop(struct inch_dma *dma)
{
	uint32_t reg;

	if (readl_poll_timeout(dma->regs + INCH_DMA_OR, reg,
			       reg & INCH_DMA_OR_STOP, 100, 1000000)) {
		dev_err(dma->dev, "channel failed to stop\n");
		dev_err(dma->dev, "chor: %08x, chsr: %08x\n",
			readl(dma->regs + INCH_DMA_OR),
			readl(dma->regs + INCH_DMA_SR));
		return -EIO;
	}

	return 0;
}

static int inch_dma_stop(struct inch_dma *dma)
{
	int err;

	/* Not interruptible: a signal here would leave the channel armed. */
	mutex_lock(&dma->lock);

	if (dma->direction == DMA_TO_DEVICE)
		writel(INCH_DMA_OR_STOP, dma->regs + INCH_DMA_OR);

	err = __inch_wait_for_stop(dma);
	if (err) {
		writel(INCH_DMA_OR_STOP, dma->regs + INCH_DMA_OR);
		err = __inch_wait_for_stop(dma);
	}

	__inch_dma_trace(dma, "stop");

	mutex_unlock(&dma->lock);

	return err;
}

static int inch_dma_start(struct inch_dma *dma)
{
	uint32_t reg;
	int err;

	err = mutex_lock_interruptible(&dma->lock);
	if (err)
		return err;

	if (dma->cr & INCH_DMA_CR_LINK_CHAIN) {
		writeq(dma->dma_addr, dma->regs + INCH_DMA_LAR);
		writel(dma->dma_sz, dma->regs + INCH_DMA_LSR);
	} else {
		writeq(dma->dma_addr, dma->regs + INCH_DMA_BAR);
		writel(dma->dma_sz, dma->regs + INCH_DMA_BSR);
	}

	writel(dma->cr, dma->regs + INCH_DMA_CR);
	writel(INCH_DMA_OR_START | INCH_DMA_OR_CLRTTC, dma->regs + INCH_DMA_OR);

	if (dma->cr & INCH_DMA_CR_LINK_CHAIN) {
		if (readl_poll_timeout(dma->regs + INCH_DMA_SR, reg,
				       reg & INCH_DMA_SR_READY, 10, 1000)) {
			dev_err(dma->dev, "FIFO not ready, reg: 0x%08x\n", reg);
			err = -EIO;
			goto err;
		}
	}

err:
	__inch_dma_trace(dma, "start");
	mutex_unlock(&dma->lock);
	return err;
}

static bool __inch_dma_is_configured(struct inch_dma *dma)
{
	return ((dma->cr & INCH_DMA_CR_LINK_CHAIN) && dma->link_pages &&
		dma->num_link_pages) ||
	       dma->dma_sz;
}

static bool inch_dma_is_configured(struct inch_dma *dma)
{
	bool ret;

	mutex_lock(&dma->lock);
	ret = __inch_dma_is_configured(dma);
	mutex_unlock(&dma->lock);

	return ret;
}

static int inch_dma_unconfigure(struct inch_dma *dma)
{
	int i, err = 0;

	/* Not interruptible: a signal here would strand the attached dma_buf. */
	mutex_lock(&dma->lock);

	if (!__inch_dma_is_configured(dma)) {
		err = -EALREADY;
		goto err;
	}

	if (dma->cr & INCH_DMA_CR_LINK_CHAIN) {
		dma_unmap_sg(dma->dev, dma->link_sgt.sgl, dma->link_sgt.nents,
			     DMA_TO_DEVICE);

		sg_free_table(&dma->link_sgt);

		for (i = 0; i < dma->num_link_pages; i++)
			put_page(dma->link_pages[i]);

		vfree(dma->link_pages);

		dma->link_pages = NULL;
		dma->num_link_pages = 0;
	}

	dma->dma_addr = 0;
	dma->dma_sz = 0;

err:
	mutex_unlock(&dma->lock);
	return err;
}

static int inch_dma_configure_normal(struct inch_dma *dma, dma_addr_t addr,
				     unsigned int size,
				     enum dma_data_direction dir)
{
	int err;

	err = mutex_lock_interruptible(&dma->lock);
	if (err)
		return err;

	if (__inch_dma_is_configured(dma)) {
		err = -EALREADY;
		goto err_unlock;
	}

	dev_dbg(dma->dev, "configure normal\n");

	dma->cr = INCH_DMA_CR_NORMAL;
	dma->direction = dir;
	dma->dma_addr = addr;
	dma->dma_sz = size;

err_unlock:
	mutex_unlock(&dma->lock);
	return err;
}

/*
 * This configures an InCh DMA channel for a continuous circular transfer to
 * the provided sgt, which should already be mapped.
 */
static int inch_dma_configure(struct inch_dma *dma, struct sg_table *sgt,
			      enum dma_data_direction direction)
{
	struct scatterlist *data_sg, *link_sg;
	struct inch_link *last_link;
	unsigned int num_links;
	dma_addr_t link_addr;
	unsigned int link_sz;
	void *v, *this_link;
	int i, err;

	err = mutex_lock_interruptible(&dma->lock);
	if (err)
		return err;

	if (__inch_dma_is_configured(dma)) {
		err = -EALREADY;
		goto err_unlock;
	}

	dev_dbg(dma->dev, "configure sgl\n");

	dma->direction = direction;
	dma->cr = INCH_DMA_CR_LINK_CHAIN;

	num_links = DIV_ROUND_UP(sgt->nents, dma->sgl_per_link);
	dma->num_link_pages =
		DIV_ROUND_UP(num_links, PAGE_SIZE / dma->link_size);

	dma->link_pages = vzalloc(dma->num_link_pages * sizeof(struct page *));
	if (!dma->link_pages) {
		err = -ENOMEM;
		goto err_unlock;
	}

	for (i = 0; i < dma->num_link_pages; i++) {
		dma->link_pages[i] = alloc_page(GFP_KERNEL | GFP_DMA32);
		if (!dma->link_pages[i]) {
			err = -ENOMEM;
			goto err_pages;
		}
	}

	err = sg_alloc_table_from_pages(&dma->link_sgt, dma->link_pages,
					dma->num_link_pages, 0,
					SCATTERLIST_MAX_SEGMENT, GFP_KERNEL);
	if (err)
		goto err_pages;

	if (!dma_map_sg(dma->dev, dma->link_sgt.sgl, dma->link_sgt.nents,
			DMA_TO_DEVICE)) {
		err = -ENOMEM;
		goto err_table;
	}

	dma_sync_sg_for_cpu(dma->dev, dma->link_sgt.sgl, dma->link_sgt.nents,
			    DMA_TO_DEVICE);

	v = vmap(dma->link_pages, dma->num_link_pages, VM_MAP, PAGE_KERNEL);
	if (!v) {
		err = -ENOMEM;
		goto err_unmap;
	}

	if (num_links == 1)
		num_links++;

	this_link = v;
	last_link = v + (dma->link_size * (num_links - 1));

	data_sg = sgt->sgl;
	link_sg = dma->link_sgt.sgl;
	link_addr = sg_dma_address(link_sg);
	link_sz = sg_dma_len(link_sg);

	for (i = 0; data_sg; i++) {
		__inch_fill_link(dma, &data_sg, last_link, this_link,
				 link_addr);

		if (!data_sg && i == 0)
			data_sg = sgt->sgl;

		last_link = this_link;
		this_link += dma->link_size;

		link_addr += dma->link_size;
		link_sz -= dma->link_size;

		if (!link_sz && data_sg) {
			link_sg = sg_next(link_sg);
			WARN_ON(!link_sg);
			link_addr = sg_dma_address(link_sg);
			link_sz = sg_dma_len(link_sg);
		}
	}

	if (num_links == 2)
		last_link->flags = INCH_LINK_FLAG_REUSE;

	dma->dma_addr = last_link->next_link_addr;
	dma->dma_sz = last_link->next_link_size;

#if TRACE
	dev_dbg(dma->dev, "link_addr: %016llx, link_sz: %08x\n",
		(unsigned long long)dma->dma_addr, dma->dma_sz);

	this_link = v;
	for (i = 0; i < num_links; i++) {
		__inch_trace_link(dma, this_link);
		this_link += dma->link_size;
	}
#endif

	vunmap(v);

	dma_sync_sg_for_device(dma->dev, dma->link_sgt.sgl, dma->link_sgt.nents,
			       DMA_TO_DEVICE);

	mutex_unlock(&dma->lock);
	return 0;
err_unmap:
	dma_unmap_sg(dma->dev, dma->link_sgt.sgl, dma->link_sgt.nents,
		     DMA_TO_DEVICE);
err_table:
	sg_free_table(&dma->link_sgt);
err_pages:
	for (i = 0; i < dma->num_link_pages; i++)
		put_page(dma->link_pages[i]);
	vfree(dma->link_pages);
err_unlock:
	mutex_unlock(&dma->lock);
	return err;
}

static ssize_t session_count_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct nib310rio_dev *rio = dev_get_drvdata(dev);
	int count;

	mutex_lock(&rio->lock);
	count = rio->open_count;
	mutex_unlock(&rio->lock);

	return scnprintf(buf, PAGE_SIZE, "%d\n", count);
}
DEVICE_ATTR_RO(session_count);

static struct attribute *lvfpga_attrs[] = { &dev_attr_session_count.attr,
					    NULL };

static const struct attribute_group lvfpga_group = {
	.attrs = lvfpga_attrs,
};

static const struct attribute_group *lvfpga_groups[] = { &lvfpga_group, NULL };

static int nib310rio_open(struct inode *inode, struct file *filp)
{
	struct nib310rio_dev *rio;
	int err = 0;

	dev_dbg(NULL, "nib310rio_open() called\n");

	rio = container_of(inode->i_cdev, struct nib310rio_dev, cdev);
	filp->private_data = rio;

	mutex_lock(&rio->lock);
	if (rio->open_count < 0) {
		err = -ECONNREFUSED;
		goto err;
	}
	rio->open_count++;

err:
	mutex_unlock(&rio->lock);
	return 0;
}

static int nib310rio_release(struct inode *inode, struct file *filp)
{
	struct nib310rio_dev *rio = filp->private_data;
	struct nib310rio_irq_ctx *ctx;
	int id, err = 0;

	dev_dbg(&rio->dev, "nib310rio_release() called\n");

	mutex_lock(&rio->irq_lock);
	idr_for_each_entry(&rio->irq_ctxs, ctx, id) {
		if (ctx->filp == filp) {
			idr_remove(&rio->irq_ctxs, id);
			kfree(ctx);
		}
	}
	mutex_unlock(&rio->irq_lock);

	mutex_lock(&rio->lock);
	rio->open_count--;
	mutex_unlock(&rio->lock);

	return err;
}

static int nib310rio_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct nib310rio_dev *rio = filp->private_data;
	unsigned long offset, size, pfn;
	struct page *page;

	dev_dbg(&rio->dev, "mmap() called\n");

	offset = vma->vm_pgoff << PAGE_SHIFT;
	size = vma->vm_end - vma->vm_start;

	vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);

	page = vmalloc_to_page(rio->regs + offset);
	pfn = page_to_phys(page) >> PAGE_SHIFT;

	// Print offset, size page and pfn
	dev_dbg(&rio->dev,
		"mmap() offset: %lx, size: %lx, page: %p, pfn: %lx\n", offset,
		size, page, pfn);

	return io_remap_pfn_range(vma, vma->vm_start, pfn, size,
				  vma->vm_page_prot);
}

static long nib310rio_ioctl_irq_ctx_alloc(struct nib310rio_dev *rio,
					  struct file *filp,
					  __u32 __user *ctx_id)
{
	struct nib310rio_irq_ctx *ctx;
	int err;

	if (!access_ok(ctx_id, sizeof(*ctx_id)))
		return -EFAULT;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->filp = filp;
	init_completion(&ctx->comp);

	err = idr_alloc(&rio->irq_ctxs, ctx, 0, 4096, GFP_KERNEL);
	if (err < 0) {
		kfree(ctx);
		return -ENOSPC;
	}

	__put_user((uint32_t)err, ctx_id);

	return 0;
}

static long nib310rio_ioctl_irq_ctx_free(struct nib310rio_dev *rio,
					 __u32 __user *ctx_id)
{
	struct nib310rio_irq_ctx *ctx;
	int id;

	if (get_user(id, ctx_id))
		return -EFAULT;

	mutex_lock(&rio->irq_lock);
	ctx = idr_remove(&rio->irq_ctxs, id);
	mutex_unlock(&rio->irq_lock);
	if (!ctx)
		return -EINVAL;

	kfree(ctx);

	return 0;
}

static long
nib310rio_ioctl_irq_wait(struct nib310rio_dev *rio,
			 struct ioctl_nib310rio_irq_wait __user *wait)
{
	struct nib310rio_irq_ctx *ctx;
	uint32_t mask, timeout;
	long err;
	int id;

	if (!access_ok(wait, sizeof(*wait)))
		return -EFAULT;

	__get_user(mask, &wait->mask);
	__get_user(timeout, &wait->timeout_ms);

	if (timeout == 0) {
		__put_user(1, &wait->timed_out);
		__put_user(0, &wait->asserted);
	}

	__get_user(id, &wait->ctx);

	mutex_lock(&rio->irq_lock);
	ctx = idr_find(&rio->irq_ctxs, id);
	if (!ctx) {
		mutex_unlock(&rio->irq_lock);
		return -EINVAL;
	}

	ctx->irq_mask = mask;
	mutex_unlock(&rio->irq_lock);

	err = wait_for_completion_io_timeout(&ctx->comp,
					     msecs_to_jiffies(timeout));
	if (err < 0)
		return err;

	__put_user(err == 0, &wait->timed_out);
	__put_user(ctx->asserted, &wait->asserted);

	return 0;
}

static long nib310rio_ioctl_irq_ack(struct nib310rio_dev *rio,
				    __u32 __user *ack)
{
	uint32_t mask;

	if (get_user(mask, ack))
		return -EFAULT;

	return 0;
}

static long nib310rio_ioctl_peek32(struct nib310rio_dev *rio, void __user *argp)
{
	struct ioctl_nib310rio_reg32 reg32;
	if (copy_from_user(&reg32, argp, sizeof(reg32)))
		return -EFAULT;
	reg32.value = readl(rio->regs + reg32.offset);
	dev_dbg(&rio->dev, "PEEK32: offset=0x%08x, addr=%p, value=0x%08x\n",
		reg32.offset, (void *)(rio->regs + reg32.offset), reg32.value);
	if (copy_to_user(argp, &reg32, sizeof(reg32)))
		return -EFAULT;
	return 0;
}

static long nib310rio_ioctl_poke32(struct nib310rio_dev *rio, void __user *argp)
{
	struct ioctl_nib310rio_reg32 reg32;
	if (copy_from_user(&reg32, argp, sizeof(reg32)))
		return -EFAULT;
	dev_dbg(&rio->dev, "POKE32: offset=0x%08x, addr=%p, value=0x%08x\n",
		reg32.offset, (void *)(rio->regs + reg32.offset), reg32.value);
	writel(reg32.value, rio->regs + reg32.offset);
	return 0;
}

static long nib310rio_ioctl_peek64(struct nib310rio_dev *rio, void __user *argp)
{
	struct ioctl_nib310rio_reg64 reg64;
	if (copy_from_user(&reg64, argp, sizeof(reg64)))
		return -EFAULT;
	reg64.value = readq(rio->regs + reg64.offset);
	dev_dbg(&rio->dev, "PEEK64: offset=0x%08x, addr=%p, value=0x%016llx\n",
		reg64.offset, (void *)(rio->regs + reg64.offset), reg64.value);
	if (copy_to_user(argp, &reg64, sizeof(reg64)))
		return -EFAULT;
	return 0;
}

static long nib310rio_ioctl_poke64(struct nib310rio_dev *rio, void __user *argp)
{
	struct ioctl_nib310rio_reg64 reg64;
	if (copy_from_user(&reg64, argp, sizeof(reg64)))
		return -EFAULT;
	dev_dbg(&rio->dev, "POKE64: offset=0x%08x, addr=%p, value=0x%016llx\n",
		reg64.offset, (void *)(rio->regs + reg64.offset), reg64.value);
	writeq(reg64.value, rio->regs + reg64.offset);
	return 0;
}

static long nib310rio_ioctl(struct file *filp, unsigned int cmd,
			    unsigned long arg)
{
	struct nib310rio_dev *rio = filp->private_data;
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case NIB310RIO_IOC_IRQ_CTX_ALLOC:
		dev_dbg(&rio->dev, "IOCTL: IRQ_CTX_ALLOC (%u)\n", cmd);
		return nib310rio_ioctl_irq_ctx_alloc(rio, filp, argp);
	case NIB310RIO_IOC_IRQ_CTX_FREE:
		dev_dbg(&rio->dev, "IOCTL: IRQ_CTX_FREE (%u)\n", cmd);
		return nib310rio_ioctl_irq_ctx_free(rio, argp);
	case NIB310RIO_IOC_IRQ_WAIT:
		dev_dbg(&rio->dev, "IOCTL: IRQ_WAIT (%u)\n", cmd);
		return nib310rio_ioctl_irq_wait(rio, argp);
	case NIB310RIO_IOC_IRQ_ACK:
		dev_dbg(&rio->dev, "IOCTL: IRQ_ACK (%u)\n", cmd);
		return nib310rio_ioctl_irq_ack(rio, argp);
	case NIB310RIO_IOC_PEEK32:
		return nib310rio_ioctl_peek32(rio, argp);
	case NIB310RIO_IOC_POKE32:
		return nib310rio_ioctl_poke32(rio, argp);
	case NIB310RIO_IOC_PEEK64:
		return nib310rio_ioctl_peek64(rio, argp);
	case NIB310RIO_IOC_POKE64:
		return nib310rio_ioctl_poke64(rio, argp);
	default:
		dev_err(&rio->dev, "unknown ioctl: %u\n", cmd);
		return -ENOTTY;
	}
};

static const struct file_operations nib310rio_fops = {
	.owner = THIS_MODULE,
	.open = nib310rio_open,
	.release = nib310rio_release,
	.mmap = nib310rio_mmap,
	.unlocked_ioctl = nib310rio_ioctl,
	.compat_ioctl = nib310rio_ioctl,
};

static uint64_t __fifo_get_elements_available(struct nib310rio_fifo *fifo,
					      bool update)
{
	uint64_t val;

	if (update)
		fifo->elements_txed = inch_dma_bytes_transferred(&fifo->dma) >>
				      fifo->log2_element_size;

	val = fifo->num_elements - fifo->elements_granted +
	      fifo->elements_txed - fifo->elements_acquired;

	return val;
}

static uint64_t __fifo_elements_to_bytes(struct nib310rio_fifo *fifo,
					 uint64_t cnt)
{
	uint64_t byte_cnt;

	byte_cnt = cnt + fifo->elements_granted + fifo->elements_acquired -
		   fifo->num_elements;
	byte_cnt <<= fifo->log2_element_size;

	return byte_cnt;
}

/*
 * Remember the transferred byte count read from the hardware. Reading the
 * register is a non-posted PCIe read, which stalls the CPU for microseconds, so
 * the acquire path works from this cached value and only reads the register when
 * the cached value is not enough.
 */
static void __fifo_cache_transferred(struct nib310rio_fifo *fifo,
				     uint64_t transferred)
{
	fifo->elements_txed = transferred >> fifo->log2_element_size;
}

static int nib310rio_fifo_wait_poll(struct nib310rio_fifo *fifo, uint64_t cnt,
				    uint32_t timeout_ms)
{
	uint64_t byte_cnt, transferred;
	u64 timeout_us;
	int err;

	byte_cnt = __fifo_elements_to_bytes(fifo, cnt);

	/*
	 * readx_poll_timeout() treats timeout_us == 0 as "wait forever" rather
	 * than "do not wait". User mode can legitimately pass timeout_ms == 0 to
	 * request a non-blocking check, so handle that case explicitly here.
	 */
	if (timeout_ms == 0) {
		transferred = inch_dma_bytes_transferred(&fifo->dma);
		__fifo_cache_transferred(fifo, transferred);
		return (transferred >= byte_cnt) ? 0 : -ETIMEDOUT;
	}

	/* 0xFFFFFFFF is our infinite-timeout sentinel; map it to timeout_us == 0. */
	timeout_us = (timeout_ms == 0xFFFFFFFFU) ? 0 : (u64)timeout_ms * 1000;

	err = readx_poll_timeout(inch_dma_bytes_transferred, &fifo->dma,
				 transferred, (transferred >= byte_cnt), 50,
				 timeout_us);
	__fifo_cache_transferred(fifo, transferred);

	return err;
}

static int nib310rio_fifo_wait_interrupt(struct nib310rio_fifo *fifo,
					 uint64_t cnt, uint32_t timeout_ms)
{
	uint64_t byte_cnt;

	byte_cnt = __fifo_elements_to_bytes(fifo, cnt);

	if (inch_dma_bytes_transferred(&fifo->dma) >= byte_cnt)
		return 0;

	return inch_dma_wait_for_bytes_xfrd(&fifo->dma, byte_cnt, timeout_ms);
}

static int nib310rio_fifo_wait_hybrid(struct nib310rio_fifo *fifo, uint64_t cnt,
				      uint32_t timeout_ms)
{
	uint32_t poll_timeout;
	uint32_t max_poll = 100;
	int err;

	poll_timeout = min(max_poll, timeout_ms);
	if (poll_timeout >= timeout_ms)
		timeout_ms = 0;
	else if (timeout_ms != 0xFFFFFFFF)
		timeout_ms -= poll_timeout;

	err = nib310rio_fifo_wait_poll(fifo, cnt, poll_timeout);
	if (err == -ETIMEDOUT)
		err = nib310rio_fifo_wait_interrupt(fifo, cnt, timeout_ms);

	return err;
}

static void __fifo_grant_elements(struct nib310rio_fifo *fifo, uint64_t cnt)
{
	uint64_t bytes;
	bytes = cnt << fifo->log2_element_size;
	writel(bytes, fifo->regs + LVFPGA_DMA_GRANT);
	fifo->elements_granted += cnt;
}

/* Regrant RX elements because software no longer consumes them during stop. */
static void __fifo_recycle_rx_elements(struct nib310rio_fifo *fifo)
{
	uint64_t available;
	available = __fifo_get_elements_available(fifo, true);
	if (available)
		__fifo_grant_elements(fifo, available);
}

static bool __fifo_has_buffer(struct nib310rio_fifo *fifo)
{
	return inch_dma_is_configured(&fifo->dma) && fifo->dma_buf;
}

static bool __fifo_is_running(struct nib310rio_fifo *fifo)
{
	return fifo->is_running;
}

/*
 * Acquires elements for software's use. After calling this, usermode can
 * read/write the acquired region
 */
static int nib310rio_fifo_acquire_elements(struct nib310rio_fifo *fifo,
					   uint64_t cnt, uint32_t timeout_ms,
					   uint64_t *available)
{
	int err;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	if (fifo->is_stopping || fifo->stop_pending) {
		err = -EBUSY;
		goto out;
	}

	if (!__fifo_is_running(fifo)) {
		err = -EINVAL;
		goto out;
	}

	if (cnt > fifo->num_elements) {
		err = -EINVAL;
		goto out;
	}

	/*
	 * Work from the cached transferred count first. It never overestimates
	 * what is available (the hardware count only grows), so a stale value
	 * only costs a refresh, which the wait function does as part of waiting.
	 * A request for zero elements only reports the availability, so read the
	 * hardware count for it.
	 */
	*available = __fifo_get_elements_available(fifo, cnt == 0);
	if (cnt > *available) {
		// Return immediately if the timeout is zero for the control FIFO, as waiting for elements can end up taking over a millisecond.
		// Not doing this for the data FIFOs as that resulted in errors stating "Dropping Packet with no receiver". It is more
		// important for the control FIFO since that is constantly calling to see if any packets are available, and so it will often
		// be called in a situation where there is no packet to receive and will timeout, so we want the timeout to be thrown immediately.
		// The count above may be stale (cached), so read the hardware count once before giving up.
		if (timeout_ms == 0 && fifo->channel == 0) {
			*available = __fifo_get_elements_available(fifo, true);
			if (cnt > *available)
				err = -ETIMEDOUT;
		} else {
			err = fifo->wait_for_elements(fifo, cnt, timeout_ms);
			/*
			 * Only the polling wait stores the count it reads. After
			 * the other strategies, refresh it, also when the wait
			 * timed out, so the availability reported to user mode
			 * includes what arrived while waiting.
			 */
			if (fifo->wait_for_elements != nib310rio_fifo_wait_poll)
				__fifo_get_elements_available(fifo, true);
		}
		if (err)
			goto out;
	}

	fifo->elements_acquired += cnt;

	err = dma_buf_begin_cpu_access(fifo->dma_buf, fifo->direction);
out:
	*available = __fifo_get_elements_available(fifo, false);

	if (err == -ETIMEDOUT && fifo->abort)
		err = -EPERM;

	mutex_unlock(&fifo->lock);
	return err;
}

/*
 * Releases elements for software's use and back to hardware
 */
static int nib310rio_fifo_release_elements(struct nib310rio_fifo *fifo,
					   uint64_t cnt)
{
	int err;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	if (fifo->is_stopping || fifo->stop_pending) {
		err = -EBUSY;
		goto err;
	}

	if (!__fifo_is_running(fifo)) {
		err = -EINVAL;
		goto err;
	}

	if (cnt > fifo->elements_acquired) {
		err = -EINVAL;
		goto err;
	}

	err = dma_buf_end_cpu_access(fifo->dma_buf, fifo->direction);
	if (err)
		goto err;

	__fifo_grant_elements(fifo, cnt);
	fifo->elements_acquired -= cnt;

err:
	mutex_unlock(&fifo->lock);
	return err;
}

/* Recycle RX elements until the FPGA reports that the flush is complete. */
static int __fifo_wait_for_disable(struct nib310rio_fifo *fifo)
{
	uint32_t dma_control_sr;

	ktime_t deadline =
		ktime_add_ms(ktime_get(), LVFPGA_DMA_FLUSH_TIMEOUT_MS);

	for (;;) {
		__fifo_recycle_rx_elements(fifo);
		dma_control_sr = readl(fifo->regs + LVFPGA_DMA_SR);

		if (dma_control_sr & LVFPGA_DMA_SR_DISABLE)
			return 0;

		if (ktime_compare(ktime_get(), deadline) >= 0)
			return -ETIMEDOUT;

		/* Let other operations observe is_stopping and fail promptly. */
		mutex_unlock(&fifo->lock);
		usleep_range(LVFPGA_DMA_FLUSH_POLL_INTERVAL_US,
			     LVFPGA_DMA_FLUSH_POLL_INTERVAL_US * 2);
		mutex_lock(&fifo->lock);

		/* Removal may have torn the FIFO down and unmapped its regs. */
		if (fifo->is_removing)
			return -ENODEV;
	}
}

static int __fifo_start(struct nib310rio_fifo *fifo)
{
	int err;

	if (!__fifo_has_buffer(fifo))
		return -ENOTCONN;

	if (fifo->is_stopping || fifo->stop_pending)
		return -EBUSY;

	if (fifo->is_removing)
		return -ENODEV;

	if (__fifo_is_running(fifo))
		return -EALREADY;

	fifo->elements_acquired = 0;
	fifo->elements_granted = 0;
	fifo->elements_txed = 0;

	writel(LVFPGA_DMA_CR_ENABLE | LVFPGA_DMA_CR_CLEAR,
	       fifo->regs + LVFPGA_DMA_CR);

	err = inch_dma_start(&fifo->dma);
	if (err)
		return err;

	fifo->abort = 0;
	fifo->is_running = 1;

	if (!fifo->host_to_target)
		__fifo_grant_elements(fifo, fifo->num_elements);

	return 0;
}

static int nib310rio_fifo_start(struct nib310rio_fifo *fifo)
{
	int err;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	err = __fifo_start(fifo);

	mutex_unlock(&fifo->lock);
	return err;
}

static int __fifo_stop(struct nib310rio_fifo *fifo)
{
	int err;

	if (fifo->is_removing)
		return -ENODEV;

	if (!__fifo_has_buffer(fifo))
		return -ENOTCONN;

	if (!__fifo_is_running(fifo) || fifo->is_stopping)
		return -EALREADY;

	if (!fifo->host_to_target) {
		if (!fifo->stop_pending) {
			/*
			 * RX elements acquired by a process may be abandoned
			 * when it exits. Recycle them before flushing so the
			 * FPGA can drain pending data while the DMA buffer
			 * remains mapped.
			 */
			fifo->elements_acquired = 0;
			__fifo_recycle_rx_elements(fifo);
			writel(LVFPGA_DMA_CR_DISABLE_W_FLUSH,
			       fifo->regs + LVFPGA_DMA_CR);
			fifo->stop_pending = true;
		}

		fifo->is_stopping = true;
		err = __fifo_wait_for_disable(fifo);
		fifo->is_stopping = false;
		if (err) {
			dev_warn(&fifo->dev,
				 "FIFO disable with flush failed (err=%d)\n",
				 err);
			return err;
		}
	}

	err = inch_dma_stop(&fifo->dma);

	dev_dbg(&fifo->dev, "__fifo_stop() LVFPGA_DMA_GRANT: %08x\n",
		readl(fifo->regs + LVFPGA_DMA_GRANT));

	if (err)
		return err;

	fifo->is_running = 0;
	fifo->stop_pending = false;

	return 0;
}

static int nib310rio_fifo_stop(struct nib310rio_fifo *fifo)
{
	int err;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	err = __fifo_stop(fifo);

	mutex_unlock(&fifo->lock);
	return err;
}

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%s\n", fifo->name);
}
DEVICE_ATTR_RO(name);

static ssize_t direction_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%s\n",
			 fifo->host_to_target ? "host to target" :
						"target to host");
}
DEVICE_ATTR_RO(direction);

static ssize_t element_bytes_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%u\n", 1U << fifo->log2_element_size);
}
DEVICE_ATTR_RO(element_bytes);

static ssize_t baggage_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);
	unsigned long long baggage;

	baggage = readq(fifo->dma.regs + INCH_DMA_BR);

	return scnprintf(buf, PAGE_SIZE, "0x%llx\n", baggage);
}

static ssize_t baggage_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);
	unsigned long baggage;

	if (kstrtoul(buf, 0, &baggage))
		return -EINVAL;

	writeq(baggage, fifo->dma.regs + INCH_DMA_BR);

	return count;
}
DEVICE_ATTR_RW(baggage);

static const struct {
	const char *name;
	int (*func)(struct nib310rio_fifo *, uint64_t, uint32_t);
} strategies[] = {
	{ "interrupt", nib310rio_fifo_wait_interrupt },
	{ "poll", nib310rio_fifo_wait_poll },
	{ "hybrid", nib310rio_fifo_wait_hybrid },
};

static ssize_t wait_strategy_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);
	const char *name = "unknown";
	int err, i;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	for (i = 0; i < ARRAY_SIZE(strategies); i++)
		if (strategies[i].func == fifo->wait_for_elements) {
			name = strategies[i].name;
			break;
		}

	mutex_unlock(&fifo->lock);

	return scnprintf(buf, PAGE_SIZE, "%s\n", name);
}

static ssize_t wait_strategy_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);
	int err, i;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	for (i = 0; i < ARRAY_SIZE(strategies); i++)
		if (!strcmp(strategies[i].name, buf)) {
			fifo->wait_for_elements = strategies[i].func;
			break;
		}

	mutex_unlock(&fifo->lock);

	return (i == ARRAY_SIZE(strategies)) ? -EINVAL : count;
}
DEVICE_ATTR_RW(wait_strategy);

static ssize_t max_poll_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%u\n", fifo->max_poll);
}

static ssize_t max_poll_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct nib310rio_fifo *fifo = dev_get_drvdata(dev);
	unsigned long max_poll;

	if (kstrtoul(buf, 0, &max_poll))
		return -EINVAL;

	fifo->max_poll = max_poll;

	return count;
}
DEVICE_ATTR_RW(max_poll);

static struct attribute *fifo_attrs[] = { &dev_attr_name.attr,
					  &dev_attr_direction.attr,
					  &dev_attr_element_bytes.attr,
					  &dev_attr_baggage.attr,
					  &dev_attr_wait_strategy.attr,
					  &dev_attr_max_poll.attr,
					  NULL };

static const struct attribute_group fifo_group = {
	.attrs = fifo_attrs,
};

static const struct attribute_group *fifo_groups[] = { &fifo_group, NULL };

static int __fifo_detach_buf(struct nib310rio_fifo *fifo)
{
	int err;

	if (__fifo_is_running(fifo))
		return -EBUSY;

	err = inch_dma_unconfigure(&fifo->dma);
	/* An already-unconfigured channel must not strand the dma_buf reference. */
	if (err && err != -EALREADY)
		goto err;
	err = 0;

	if (fifo->table) {
		dma_buf_unmap_attachment(fifo->attach, fifo->table,
					 fifo->direction);
		fifo->table = NULL;
	}

	if (fifo->attach) {
		dma_buf_detach(fifo->dma_buf, fifo->attach);
		fifo->attach = NULL;
	}

	if (fifo->dma_buf) {
		dma_buf_put(fifo->dma_buf);
		fifo->dma_buf = NULL;
	}

err:
	return err;
}

static int nib310rio_fifo_open(struct inode *inode, struct file *filp)
{
	struct nib310rio_fifo *fifo;
	int err;

	fifo = container_of(inode->i_cdev, struct nib310rio_fifo, cdev);

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	if (fifo->is_open || fifo->is_stopping)
		err = -EBUSY;
	else if (__fifo_has_buffer(fifo)) {
		/* Retry cleanup from a previous close before accepting a new session. */
		if (__fifo_is_running(fifo))
			err = __fifo_stop(fifo);
		if (!err)
			err = __fifo_detach_buf(fifo);
	}
	if (!err)
		fifo->is_open = true;

	mutex_unlock(&fifo->lock);

	filp->private_data = fifo;

	return err;
}

static int __fifo_attach_buf(struct nib310rio_fifo *fifo, int fd)
{
	struct scatterlist *sgl;
	size_t total_size = 0;
	int i, err;

	fifo->dma_buf = dma_buf_get(fd);
	if (IS_ERR(fifo->dma_buf)) {
		dev_err(&fifo->dev, "dma_buf_get failed\n");
		err = PTR_ERR(fifo->dma_buf);
		goto err;
	}

	fifo->attach = dma_buf_attach(fifo->dma_buf, fifo->dma.dev);
	if (IS_ERR(fifo->attach)) {
		dev_err(&fifo->dev, "dma_buf_attach failed\n");
		err = PTR_ERR(fifo->attach);
		goto err_attach;
	}

	fifo->table = dma_buf_map_attachment(fifo->attach, fifo->direction);
	if (IS_ERR(fifo->table)) {
		dev_err(&fifo->dev, "dma_buf_map failed\n");
		err = PTR_ERR(fifo->table);
		goto err_map;
	}

	sgl = fifo->table->sgl;
	for (i = 0; i < fifo->table->nents; i++) {
		total_size += sgl->length;
		sgl = sg_next(sgl);
	}

	fifo->num_elements = total_size >> fifo->log2_element_size;
	WARN_ON(total_size != (fifo->num_elements << fifo->log2_element_size));

	sgl = fifo->table->sgl;
	if (fifo->table->nents == 1)
		err = inch_dma_configure_normal(&fifo->dma, sg_dma_address(sgl),
						sg_dma_len(sgl),
						fifo->direction);
	else
		err = inch_dma_configure(&fifo->dma, fifo->table,
					 fifo->direction);

	if (err) {
		dev_err(&fifo->dev, "dma configure failed: %d\n", err);
		goto err_map;
	}

	return 0;
err_map:
	dma_buf_detach(fifo->dma_buf, fifo->attach);
err_attach:
	dma_buf_put(fifo->dma_buf);

	fifo->dma_buf = NULL;
	fifo->attach = NULL;
	fifo->table = NULL;
err:
	return err;
}

static int nib310rio_fifo_ioctl_set_buf(struct nib310rio_fifo *fifo,
					void __user *argp)
{
	struct ioctl_nib310rio_fifo_set_buf buf_info;
	int err;

	if (copy_from_user(&buf_info, argp, sizeof(buf_info)))
		return -EFAULT;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	if (fifo->is_removing)
		err = -ENODEV;
	else if (fifo->is_stopping || fifo->stop_pending)
		err = -EBUSY;
	else if (buf_info.fd)
		err = __fifo_attach_buf(fifo, buf_info.fd);
	else
		err = __fifo_detach_buf(fifo);

	mutex_unlock(&fifo->lock);

	return err;
}

static int nib310rio_fifo_ioctl_acquire(struct nib310rio_fifo *fifo,
					void __user *argp)
{
	struct ioctl_nib310rio_fifo_acquire acq;
	int err;

	if (copy_from_user(&acq, argp, sizeof(acq)))
		return -EFAULT;

	acq.timed_out = 0;
	acq.available = 0;

	err = nib310rio_fifo_acquire_elements(fifo, acq.elements,
					      acq.timeout_ms, &acq.available);
	if (err == -ETIMEDOUT) {
		acq.timed_out = 1;
		err = 0;
	}

	if (copy_to_user(argp, &acq, sizeof(acq)))
		return -EFAULT;

	return err;
}

static int nib310rio_fifo_ioctl_release(struct nib310rio_fifo *fifo,
					uint64_t __user *argp)
{
	uint64_t elements;

	if (get_user(elements, argp))
		return -EFAULT;

	return nib310rio_fifo_release_elements(fifo, elements);
}

static int nib310rio_fifo_ioctl_get_available(struct nib310rio_fifo *fifo,
					      uint64_t __user *argp)
{
	uint64_t available;
	int err;

	err = mutex_lock_interruptible(&fifo->lock);
	if (err)
		return err;

	if (fifo->is_removing) {
		mutex_unlock(&fifo->lock);
		return -ENODEV;
	}

	if (fifo->is_stopping || fifo->stop_pending) {
		mutex_unlock(&fifo->lock);
		return -EBUSY;
	}

	available = __fifo_get_elements_available(fifo, true);
	mutex_unlock(&fifo->lock);

	dev_dbg(&fifo->dev, "get available: %llu\n", available);

	if (put_user(available, argp))
		return -EFAULT;

	return err;
}

static long nib310rio_fifo_ioctl(struct file *filp, unsigned int cmd,
				 unsigned long arg)
{
	struct nib310rio_fifo *fifo = filp->private_data;
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case NIB310RIO_IOC_FIFO_STOP: { // Print the IOCTL being called.
		dev_dbg(&fifo->dev, "FIFO STOP IOCTL\n");
		return nib310rio_fifo_stop(fifo);
	}
	case NIB310RIO_IOC_FIFO_START: {
		dev_dbg(&fifo->dev, "FIFO START IOCTL\n");
		return nib310rio_fifo_start(fifo);
	}
	case NIB310RIO_IOC_FIFO_SET_BUF: {
		dev_dbg(&fifo->dev, "FIFO SET BUF IOCTL\n");
		return nib310rio_fifo_ioctl_set_buf(fifo, argp);
	}
	case NIB310RIO_IOC_FIFO_ACQUIRE: {
		return nib310rio_fifo_ioctl_acquire(fifo, argp);
	}
	case NIB310RIO_IOC_FIFO_RELEASE: {
		return nib310rio_fifo_ioctl_release(fifo, argp);
	}
	case NIB310RIO_IOC_FIFO_GET_AVAIL: {
		dev_dbg(&fifo->dev, "FIFO GET AVAIL IOCTL\n");
		return nib310rio_fifo_ioctl_get_available(fifo, argp);
	}
	default: {
		dev_err(&fifo->dev, "unknown ioctl: %u\n", cmd);
		return -ENOTTY;
	}
	};
}

static int nib310rio_fifo_release(struct inode *inode, struct file *filp)
{
	struct nib310rio_fifo *fifo = filp->private_data;
	int err = 0;

	mutex_lock(&fifo->lock);

	if (__fifo_is_running(fifo)) {
		err = __fifo_stop(fifo);
		if (err)
			dev_err(&fifo->dev,
				"stop failed; retaining DMA buffer for recovery\n");
	}

	if (!err && __fifo_has_buffer(fifo)) {
		if (fifo->table) {
			err = __fifo_detach_buf(fifo);
			if (err)
				dev_err(&fifo->dev,
					"DMA buffer detach failed; retaining mapping\n");
		}
	}

	fifo->is_open = false;

	mutex_unlock(&fifo->lock);

	return 0;
}

static const struct file_operations nib310rio_fifo_fops = {
	.owner = THIS_MODULE,
	.open = nib310rio_fifo_open,
	.release = nib310rio_fifo_release,
	.unlocked_ioctl = nib310rio_fifo_ioctl,
	.compat_ioctl = nib310rio_fifo_ioctl,
};

static void nib310rio_irq(int io_irq, void *priv)
{
	struct nib310rio_dev *rio = priv;
	mutex_lock(&rio->irq_lock);
	mutex_unlock(&rio->irq_lock);
}

static void nib310rio_fifo_dev_release(struct device *dev)
{
	struct nib310rio_fifo *fifo =
		container_of(dev, struct nib310rio_fifo, dev);

	dev_dbg(dev, "fifo_dev_release\n");
	kfree(fifo);
}

/*
Stream Circuit	IRQ	Register Offsets	Purpose
0	0	0xF800-0xF828	Input stream for RFNoC Control
1	1	0xF840-0xF868	Input stream from data streamer 1
2	2	0xF880-0xF8A8	Input stream from data streamer 2
3	3	0xF8C0-0xF8E8	Input stream from data streamer 3
4	4	0xF900-0xF928	Input stream from data streamer 4
5	5	0xF940-0xF968	Output stream for RFNoC Control
6	6	0xF980-0xF9A8	Output stream from data streamer 1
7	7	0xF9C0-0xF9E8	Output stream from data streamer 2
8	8	0xFA00-0xFA28	Output stream from data streamer 3
9	9	0xFA40-0xFA68	Output stream from data streamer 4
*/

struct fifo_info {
	const char *name;
	uint32_t channel;
	bool host_to_target;
};

static const struct fifo_info fifo_infos[] = {
	{ "input_rfnoc_control", 0, false },
	{ "input_streamer1", 1, false },
	{ "input_streamer2", 2, false },
	{ "input_streamer3", 3, false },
	{ "input_streamer4", 4, false },
	{ "output_rfnoc_control", 5, true },
	{ "output_streamer1", 6, true },
	{ "output_streamer2", 7, true },
	{ "output_streamer3", 8, true },
	{ "output_streamer4", 9, true },
};

static void nib310rio_fifo_setup(struct nib310rio_fifo *fifo, uint32_t channel,
				 const char *name, bool host_to_target)
{
	uint32_t bits = 64;
	fifo->name = name;
	fifo->channel = channel;
	fifo->host_to_target = host_to_target;
	fifo->log2_element_size = ilog2(bits / 8);

	fifo->direction = fifo->host_to_target ? DMA_TO_DEVICE :
						 DMA_FROM_DEVICE;
}

static int nib310rio_fifo_probe(struct nib310rio_dev *rio,
				const struct fifo_info *info)
{
	struct nib310rio_fifo *fifo;
	int err;

	fifo = kzalloc(sizeof(*fifo), GFP_KERNEL);
	if (!fifo)
		return -ENOMEM;

	mutex_init(&fifo->lock);

	device_initialize(&fifo->dev);
	dev_set_drvdata(&fifo->dev, fifo);
	fifo->dev.parent = &rio->dev;
	fifo->dev.release = nib310rio_fifo_dev_release;
	fifo->dev.class = nib310rio_class;
	fifo->dev.groups = fifo_groups;

	nib310rio_fifo_setup(fifo, info->channel, info->name,
			     info->host_to_target);

	err = dev_set_name(&fifo->dev, "nib310rio%dfifo%d", rio->dev_id,
			   fifo->channel);
	if (err)
		goto err;

	err = inch_dma_init(&fifo->dma, &rio->inch, fifo->channel);
	if (err)
		goto err;

	fifo->regs = rio->regs + FIXED_LOGIC_DMA_COMM_IFC_BAR_OFFSET +
		     FIXED_LOGIC_DMA_COMM_IFC_STREAM0_OFFSET +
		     fifo->channel * 0x40;

	err = ida_alloc(&dev_minors, GFP_KERNEL);
	if (err < 0)
		goto err_unmap;

	fifo->wait_for_elements = nib310rio_fifo_wait_poll;
	fifo->max_poll = 10;

	fifo->dev.devt = MKDEV(nib310rio_major, err);
	cdev_init(&fifo->cdev, &nib310rio_fifo_fops);
	fifo->cdev.owner = THIS_MODULE;

	list_add_tail(&fifo->node, &rio->fifos);

	dev_info(
		&rio->dev,
		"registered %u-bit %s DMA FIFO %u with fifo regs at base 0x%lx\n",
		8 << fifo->log2_element_size,
		fifo->host_to_target ? "host-to-target" : "target-to-host",
		fifo->channel, (unsigned long)fifo->regs);

	return cdev_device_add(&fifo->cdev, &fifo->dev);
err_unmap:
err:
	put_device(&fifo->dev);
	return err;
}

/*
 * If the device is being removed from the system, the driver needs to make sure any dma buffers
 * are properly detached, so that memory does not leak on removal. __fifo_detach_buf fails to
 * properly detach when the FIFO is still running, so try to properly stop the FIFO first, then
 * set is_running to false, so that the buffer detach can proceed and not leak memory in an 
 * unrecoverable way.
 */
static void __fifo_force_teardown(struct nib310rio_fifo *fifo)
{
	int err;

	/* Observed by a concurrent flush wait once it reacquires the lock. */
	fifo->is_removing = true;
	fifo->is_stopping = false;
	fifo->stop_pending = false;

	if (__fifo_is_running(fifo)) {
		writel(0, fifo->regs + LVFPGA_DMA_CR);
		err = inch_dma_stop(&fifo->dma);
		if (err) {
			dev_err(&fifo->dev,
				"failed to stop DMA, skipping dma_buf detach: %d\n",
				err);
			return;
		}
		fifo->is_running = false;
	}

	if (fifo->dma_buf) {
		err = __fifo_detach_buf(fifo);
		if (err)
			dev_err(&fifo->dev,
				"forced DMA buffer detach failed: %d\n", err);
	}
}

static void nib310rio_fifo_remove(struct nib310rio_fifo *fifo)
{
	mutex_lock(&fifo->lock);
	__fifo_force_teardown(fifo);
	mutex_unlock(&fifo->lock);

	ida_free(&dev_minors, MINOR(fifo->dev.devt));
	cdev_device_del(&fifo->cdev, &fifo->dev);
	put_device(&fifo->dev);
}

static void nib310rio_dev_release(struct device *dev)
{
	struct nib310rio_dev *rio =
		container_of(dev, struct nib310rio_dev, dev);

	dev_dbg(dev, "release\n");
	kfree(rio);
}

static int nib310rio_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct nib310rio_fifo *fifo, *tmp;
	struct nib310rio_dev *rio;
	int err;
	int irq;
	uint8_t i;

	dev_info(&pdev->dev, "nib310rio_probe()\n");

	// Only bind to subsystem_device 0x7b9a (subsystem_vendor 0x1093)
	// Add this check to make sure that only the KC705 is detected.
	// On the PXIe-8881 controller with a TB chassis, there is a device with matching
	// 1093:C4C4 which tries to register and causes errors with this driver.
	if (pdev->subsystem_vendor != 0x1093 ||
	    pdev->subsystem_device != 0x7b9a) {
		dev_info(&pdev->dev,
			 "Skipping device with subsystem %04x:%04x\n",
			 pdev->subsystem_vendor, pdev->subsystem_device);
		return -ENODEV;
	}

	rio = kzalloc(sizeof(*rio), GFP_KERNEL);
	if (!rio)
		return -ENOMEM;
	pci_set_drvdata(pdev, rio);

	mutex_init(&rio->lock);
	mutex_init(&rio->fpga_lock);
	mutex_init(&rio->irq_lock);
	INIT_LIST_HEAD(&rio->fifos);
	idr_init(&rio->irq_ctxs);

	device_initialize(&rio->dev);
	rio->dev.parent = &pdev->dev;
	rio->dev.release = nib310rio_dev_release;
	rio->dev.class = nib310rio_class;
	rio->dev.groups = lvfpga_groups;

	dev_set_drvdata(&rio->dev, rio);

	err = ida_alloc(&dev_nrs, GFP_KERNEL);
	if (err < 0)
		goto err_out;
	rio->dev_id = err;

	err = pci_enable_device(pdev);
	if (err) {
		dev_err(&pdev->dev, "Failed to enable PCI device\n");
		goto err_free_id;
	}

	pci_set_master(pdev);

	err = pci_request_regions(pdev, "nib310rio");
	if (err) {
		dev_err(&pdev->dev, "Failed to request PCI regions\n");
		goto err_disable_device;
	}

	// This will map the entire BAR0 space
	// so rio->regs is the base address of the BAR0.
	rio->regs = pci_iomap(pdev, 0, 0);
	if (!rio->regs) {
		dev_err(&pdev->dev, "Failed to map PCI memory\n");
		err = -ENOMEM;
		goto err_release_regions;
	}

	dev_info(&pdev->dev, "BAR0 address: 0x%lx\n", (unsigned long)rio->regs);

	err = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	if (err) {
		dev_err(&pdev->dev, "Failed to set 64-bit DMA mask\n");
		err = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
		if (err) {
			dev_err(&pdev->dev, "Failed to set 32-bit DMA mask\n");
			goto err_unmap;
		}
	}

	err = ida_alloc(&dev_minors, GFP_KERNEL);
	if (err < 0)
		goto err_unmap;

	rio->dev.devt = MKDEV(nib310rio_major, err);
	cdev_init(&rio->cdev, &nib310rio_fops);
	rio->cdev.owner = THIS_MODULE;

	irq = pdev->irq;
	err = inch_init(&rio->inch, &pdev->dev, rio->regs, irq);
	if (err) {
		dev_info(&pdev->dev, "Failed to initialize InChWORM\n");
		goto err_free_minor;
	}

	err = dev_set_name(&rio->dev, "nib310rio%d", rio->dev_id);
	if (err) {
		dev_err(&pdev->dev, "Failed to set device name: %d\n", err);
		goto err_free_minor;
	}

	dev_info(&pdev->dev, "Device name: %s\n", dev_name(&rio->dev));
	dev_info(&pdev->dev, "Device major: %d, minor: %d\n",
		 MAJOR(rio->dev.devt), MINOR(rio->dev.devt));

	err = cdev_device_add(&rio->cdev, &rio->dev);
	if (err)
		goto err_free_minor;
	dev_info(&pdev->dev, "added char device\n");

	for (i = 0; i < ARRAY_SIZE(fifo_infos); i++) {
		err = nib310rio_fifo_probe(rio, &fifo_infos[i]);
		if (err)
			goto err_free_fifos;
	}

	err = inch_request_io_irq(&rio->inch, 0, nib310rio_irq, rio);
	if (err)
		goto err_free_fifos;
	dev_info(&pdev->dev, "registered IRQs \n");

	inch_enable_interrupts(&rio->inch);
	dev_info(&pdev->dev, "enabled inchworm interrupts\n");

	dev_info(&pdev->dev, "nib310rio_probe() done\n");

	return 0;

err_free_fifos:
	list_for_each_entry_safe(fifo, tmp, &rio->fifos, node)
		nib310rio_fifo_remove(fifo);
err_free_minor:
	ida_free(&dev_minors, MINOR(rio->dev.devt));
err_unmap:
	pci_iounmap(pdev, rio->regs);
err_release_regions:
	pci_release_regions(pdev);
err_disable_device:
	pci_disable_device(pdev);
err_free_id:
	ida_free(&dev_nrs, rio->dev_id);
err_out:
	dev_err(&pdev->dev, "Failed to probe NIB310RIO device with error# %d\n",
		err);
	kfree(rio);
	return err;
}

static void nib310rio_remove(struct pci_dev *pdev)
{
	struct nib310rio_dev *rio = pci_get_drvdata(pdev);
	struct nib310rio_fifo *fifo, *tmp;

	inch_disable_interrupts(&rio->inch);
	synchronize_irq(rio->inch.irq);

	list_for_each_entry_safe(fifo, tmp, &rio->fifos, node)
		nib310rio_fifo_remove(fifo);

	idr_destroy(&rio->irq_ctxs);

	ida_free(&dev_minors, MINOR(rio->dev.devt));

	ida_free(&dev_nrs, rio->dev_id);

	cdev_device_del(&rio->cdev, &rio->dev);

	pci_iounmap(pdev, rio->regs);

	pci_release_regions(pdev);

	pci_disable_device(pdev);

	put_device(&rio->dev);
}

static const struct pci_device_id nib310rio_pci_ids[] = {
	{ PCI_DEVICE(0x1093, 0xC4C4) },
	{
		0,
	}
};
MODULE_DEVICE_TABLE(pci, nib310rio_pci_ids);

static struct pci_driver nib310rio_pci_driver = {
	.name = "nib310rio",
	.id_table = nib310rio_pci_ids,
	.probe = nib310rio_probe,
	.remove = nib310rio_remove,
};

static int __init nib310rio_dev_init(void)
{
	int err;
	dev_t dev_num;

	dev_info(NULL, "NIB310RIO driver init\n");

	err = alloc_chrdev_region(&dev_num, 0, MINORMASK, DRV_NAME);
	if (err)
		goto err_out;
	nib310rio_major = MAJOR(dev_num);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 0, 0)
	nib310rio_class = class_create(DRV_NAME);
#else
	nib310rio_class = class_create(THIS_MODULE, DRV_NAME);
#endif
	if (IS_ERR(nib310rio_class)) {
		err = PTR_ERR(nib310rio_class);
		goto err_unreg;
	}

	err = pci_register_driver(&nib310rio_pci_driver);
	if (err)
		goto err_class_destroy;

	return 0;

err_class_destroy:
	class_destroy(nib310rio_class);
err_unreg:
	unregister_chrdev_region(dev_num, MINORMASK);
err_out:
	return err;
}

static void __exit nib310rio_dev_exit(void)
{
	dev_info(NULL, "NIB310RIO driver exit\n");
	pci_unregister_driver(&nib310rio_pci_driver);
	class_destroy(nib310rio_class);
	unregister_chrdev_region(MKDEV(nib310rio_major, 0), MINORMASK);
}

module_init(nib310rio_dev_init);
module_exit(nib310rio_dev_exit);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Virendra Kakade <virendra.kakade@ni.com>");
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 13, 0)
MODULE_IMPORT_NS("DMA_BUF");
#else
MODULE_IMPORT_NS(DMA_BUF);
#endif
