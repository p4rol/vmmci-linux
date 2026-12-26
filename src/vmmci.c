// SPDX-License-Identifier: GPL-2.0
/*
 * vmmci: a driver for the control device of OpenBSD's vmd (vmmci).
 *
 * vmd asks a guest to stop through this device. Without a driver, vmd
 * ends the VM at once on "vmctl stop". With this driver, the guest
 * acknowledges the request and runs its normal reboot or shutdown, and
 * vmd ends the VM when the guest resets or powers off.
 *
 * The device is a legacy virtio 0.9 device with no queues, behind one
 * I/O BAR, with an INTx interrupt. Its vendor is not virtio's, so
 * virtio_pci does not take it, and this is a plain PCI driver.
 *
 * docs/device.md describes the register layout and the protocol, from
 * OpenBSD 8.0's source. No OpenBSD code is copied.
 */

#include <linux/bitops.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/reboot.h>

#define VMMCI_VENDOR		0x0b5d	/* OpenBSD */
#define VMMCI_DEVICE		0x0777	/* VMM Control */
#define VMMCI_SUBSYS_DEVICE	0xffff	/* virtio "private id" */

/* Legacy virtio 0.9 registers, as offsets in the I/O BAR */
#define VMMCI_DEV_FEATURES	0	/* 32 bits, read */
#define VMMCI_DRV_FEATURES	4	/* 32 bits, write */
#define VMMCI_STATUS		18	/* 8 bits */
#define VMMCI_ISR		19	/* 8 bits, a read clears it */
#define VMMCI_COMMAND		20	/* 32 bits */

#define VMMCI_STATUS_ACKNOWLEDGE	0x01
#define VMMCI_STATUS_DRIVER		0x02
#define VMMCI_STATUS_DRIVER_OK		0x04

#define VMMCI_ISR_CONFIG	0x02	/* configuration changed: a command */

#define VMMCI_F_ACK		BIT(1)	/* the driver acknowledges commands */

/* The values of the command register */
#define VMMCI_CMD_NONE		0
#define VMMCI_CMD_SHUTDOWN	1
#define VMMCI_CMD_REBOOT	2
#define VMMCI_CMD_SYNCRTC	3	/* not taken: sent only with its feature */

#define VMMCI_STARTED		0	/* bit in flags: a stop is under way */

struct vmmci {
	struct pci_dev *pdev;
	void __iomem *io;
	unsigned long flags;
};

static irqreturn_t vmmci_interrupt(int irq, void *data)
{
	struct vmmci *v = data;
	struct device *dev = &v->pdev->dev;
	u32 cmd;

	/* The line may be shared: answer only for this device */
	if (!(ioread8(v->io + VMMCI_ISR) & VMMCI_ISR_CONFIG))
		return IRQ_NONE;

	cmd = ioread32(v->io + VMMCI_COMMAND);
	switch (cmd) {
	case VMMCI_CMD_SHUTDOWN:
	case VMMCI_CMD_REBOOT:
		/*
		 * Write the same value back at once: vmd then waits its long
		 * time-out in place of its short one (3 seconds).
		 */
		iowrite32(cmd, v->io + VMMCI_COMMAND);
		if (test_and_set_bit(VMMCI_STARTED, &v->flags))
			break;
		/*
		 * "vmctl stop" sends a reboot request. During a stop, vmd ends
		 * the VM at the reset, and does not start it again.
		 *
		 * Both calls only queue work that runs the init system's
		 * reboot or power-off, so they are safe in this hard interrupt
		 * handler. If that cannot start, the kernel reboots or powers
		 * off by itself: orderly_reboot() always does this, and true
		 * asks the same of orderly_poweroff().
		 */
		if (cmd == VMMCI_CMD_REBOOT) {
			dev_info(dev, "the host asks for a reboot (vmctl stop): rebooting\n");
			orderly_reboot();
		} else {
			dev_info(dev, "the host asks for a shutdown: powering off\n");
			orderly_poweroff(true);
		}
		break;
	case VMMCI_CMD_NONE:
		break;
	default:
		dev_warn_ratelimited(dev, "unknown command %u, ignored\n", cmd);
		break;
	}

	return IRQ_HANDLED;
}

static int vmmci_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct device *dev = &pdev->dev;
	struct vmmci *v;
	u32 offered, taken;
	int err;

	v = devm_kzalloc(dev, sizeof(*v), GFP_KERNEL);
	if (!v)
		return -ENOMEM;
	v->pdev = pdev;

	err = pci_enable_device(pdev);
	if (err)
		return dev_err_probe(dev, err, "cannot enable the device\n");

	if (!(pci_resource_flags(pdev, 0) & IORESOURCE_IO)) {
		err = -ENODEV;
		dev_err(dev, "BAR 0 is not an I/O BAR: %pR\n",
			&pdev->resource[0]);
		goto disable;
	}

	err = pci_request_region(pdev, 0, KBUILD_MODNAME);
	if (err) {
		dev_err(dev, "cannot request BAR 0: %d\n", err);
		goto disable;
	}

	v->io = pci_iomap(pdev, 0, 0);
	if (!v->io) {
		err = -ENOMEM;
		dev_err(dev, "cannot map BAR 0\n");
		goto release;
	}
	pci_set_drvdata(pdev, v);

	/* Reset, then say that a driver is here */
	iowrite8(0, v->io + VMMCI_STATUS);
	iowrite8(VMMCI_STATUS_ACKNOWLEDGE | VMMCI_STATUS_DRIVER,
		 v->io + VMMCI_STATUS);

	/*
	 * Take only ACK. The module does not use the host's time, so it
	 * leaves out TIMESYNC, and SYNCRTC, with which vmd would also send
	 * command 3.
	 */
	offered = ioread32(v->io + VMMCI_DEV_FEATURES);
	taken = offered & VMMCI_F_ACK;
	iowrite32(taken, v->io + VMMCI_DRV_FEATURES);
	if (!taken)
		dev_warn(dev, "the device does not offer ACK (features 0x%08x)\n",
			 offered);

	err = request_irq(pdev->irq, vmmci_interrupt, IRQF_SHARED,
			  KBUILD_MODNAME, v);
	if (err) {
		dev_err(dev, "cannot request irq %u: %d\n", pdev->irq, err);
		goto reset;
	}

	/* Last: from here vmd sends its requests, not ending the VM at once */
	iowrite8(VMMCI_STATUS_ACKNOWLEDGE | VMMCI_STATUS_DRIVER |
		 VMMCI_STATUS_DRIVER_OK, v->io + VMMCI_STATUS);

	dev_info(dev, "ready, irq %u, features 0x%08x: vmctl stop now shuts this system down\n",
		 pdev->irq, taken);
	return 0;

reset:
	iowrite8(0, v->io + VMMCI_STATUS);
	pci_iounmap(pdev, v->io);
release:
	pci_release_region(pdev, 0);
disable:
	pci_disable_device(pdev);
	return err;
}

static void vmmci_remove(struct pci_dev *pdev)
{
	struct vmmci *v = pci_get_drvdata(pdev);

	/* First: vmd then ends the VM at once on a stop, as with no driver */
	iowrite8(0, v->io + VMMCI_STATUS);
	free_irq(pdev->irq, v);
	pci_iounmap(pdev, v->io);
	pci_release_region(pdev, 0);
	pci_disable_device(pdev);
	dev_info(&pdev->dev, "removed: vmctl stop ends this system at once\n");
}

static const struct pci_device_id vmmci_ids[] = {
	{ PCI_DEVICE_SUB(VMMCI_VENDOR, VMMCI_DEVICE,
			 VMMCI_VENDOR, VMMCI_SUBSYS_DEVICE) },
	{ }
};
MODULE_DEVICE_TABLE(pci, vmmci_ids);

static struct pci_driver vmmci_driver = {
	.name		= KBUILD_MODNAME,
	.id_table	= vmmci_ids,
	.probe		= vmmci_probe,
	.remove		= vmmci_remove,
};
module_pci_driver(vmmci_driver);

MODULE_DESCRIPTION("Driver for OpenBSD vmd's control device (vmmci)");
MODULE_LICENSE("GPL");
