// SPDX-License-Identifier: GPL-2.0
/*
 * vmmci_probe: a read-only module for checking the device.
 *
 * Binds the control device of OpenBSD's vmd (vmmci) and prints its PCI
 * facts and its registers, so that the values in docs/device.md can be
 * checked on a running VM.
 *
 * It writes no register of the device. It does not read the interrupt
 * status (offset 19), as a read clears it. It does not set DRIVER_OK, so
 * vmd still ends the VM at once on "vmctl stop".
 */

#include <linux/module.h>
#include <linux/pci.h>
#include <linux/timekeeping.h>

#define VMMCI_VENDOR		0x0b5d	/* OpenBSD */
#define VMMCI_DEVICE		0x0777	/* VMM Control */
#define VMMCI_SUBSYS_DEVICE	0xffff	/* virtio "private id" */

/* Legacy virtio 0.9 registers, as offsets in the I/O BAR */
#define VMMCI_DEV_FEATURES	0	/* 32 bits */
#define VMMCI_DRV_FEATURES	4	/* 32 bits */
#define VMMCI_QUEUE_ADDR	8	/* 32 bits */
#define VMMCI_QUEUE_SIZE	12	/* 16 bits */
#define VMMCI_QUEUE_SELECT	14	/* 16 bits */
#define VMMCI_QUEUE_NOTIFY	16	/* 16 bits */
#define VMMCI_STATUS		18	/* 8 bits */
/* 19: interrupt status, 8 bits: not read here */
#define VMMCI_COMMAND		20	/* 32 bits */
#define VMMCI_TIME_SEC		24	/* 32 + 32 bits; a read of 24 takes a new time */
#define VMMCI_TIME_USEC		32	/* 32 + 32 bits */

static int vmmci_probe_probe(struct pci_dev *pdev,
			     const struct pci_device_id *id)
{
	struct device *dev = &pdev->dev;
	void __iomem *io;
	u32 sec, sec_hi, usec, usec_hi;
	time64_t guest;
	u8 pin, line;
	int err;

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

	io = pci_iomap(pdev, 0, 0);
	if (!io) {
		err = -ENOMEM;
		dev_err(dev, "cannot map BAR 0\n");
		goto release;
	}
	pci_set_drvdata(pdev, io);

	pci_read_config_byte(pdev, PCI_INTERRUPT_PIN, &pin);
	pci_read_config_byte(pdev, PCI_INTERRUPT_LINE, &line);

	dev_info(dev, "id %04x:%04x subsystem %04x:%04x class %06x revision %u\n",
		 pdev->vendor, pdev->device, pdev->subsystem_vendor,
		 pdev->subsystem_device, pdev->class, pdev->revision);
	dev_info(dev, "BAR 0 %pR, length %llu\n", &pdev->resource[0],
		 (unsigned long long)pci_resource_len(pdev, 0));
	dev_info(dev, "irq %u, pin %u, line %u, MSI capability at 0x%02x, MSI-X at 0x%02x\n",
		 pdev->irq, pin, line,
		 pci_find_capability(pdev, PCI_CAP_ID_MSI),
		 pci_find_capability(pdev, PCI_CAP_ID_MSIX));

	dev_info(dev, "features offered 0x%08x, taken 0x%08x\n",
		 ioread32(io + VMMCI_DEV_FEATURES),
		 ioread32(io + VMMCI_DRV_FEATURES));
	dev_info(dev, "queue address 0x%08x, size %u, select %u, notify %u\n",
		 ioread32(io + VMMCI_QUEUE_ADDR),
		 ioread16(io + VMMCI_QUEUE_SIZE),
		 ioread16(io + VMMCI_QUEUE_SELECT),
		 ioread16(io + VMMCI_QUEUE_NOTIFY));
	dev_info(dev, "status 0x%02x, command %u\n",
		 ioread8(io + VMMCI_STATUS), ioread32(io + VMMCI_COMMAND));

	sec = ioread32(io + VMMCI_TIME_SEC);
	sec_hi = ioread32(io + VMMCI_TIME_SEC + 4);
	usec = ioread32(io + VMMCI_TIME_USEC);
	usec_hi = ioread32(io + VMMCI_TIME_USEC + 4);
	guest = ktime_get_real_seconds();
	dev_info(dev, "host time %u.%06u (high words 0x%08x 0x%08x), guest time %lld, guest less host %lld s\n",
		 sec, usec, sec_hi, usec_hi, (long long)guest,
		 (long long)guest - (long long)sec);

	return 0;

release:
	pci_release_region(pdev, 0);
disable:
	pci_disable_device(pdev);
	return err;
}

static void vmmci_probe_remove(struct pci_dev *pdev)
{
	pci_iounmap(pdev, pci_get_drvdata(pdev));
	pci_release_region(pdev, 0);
	pci_disable_device(pdev);
	dev_info(&pdev->dev, "released\n");
}

static const struct pci_device_id vmmci_probe_ids[] = {
	{ PCI_DEVICE_SUB(VMMCI_VENDOR, VMMCI_DEVICE,
			 VMMCI_VENDOR, VMMCI_SUBSYS_DEVICE) },
	{ }
};
MODULE_DEVICE_TABLE(pci, vmmci_probe_ids);

static struct pci_driver vmmci_probe_driver = {
	.name		= KBUILD_MODNAME,
	.id_table	= vmmci_probe_ids,
	.probe		= vmmci_probe_probe,
	.remove		= vmmci_probe_remove,
};
module_pci_driver(vmmci_probe_driver);

MODULE_DESCRIPTION("Read-only probe of OpenBSD vmd's control device (vmmci)");
MODULE_LICENSE("GPL");
