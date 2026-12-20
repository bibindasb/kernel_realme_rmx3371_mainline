/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_PCIE_QCOM_H
#define _LINUX_PCIE_QCOM_H

#include <linux/errno.h>

struct pci_dev;

#ifdef CONFIG_PCIE_QCOM
int qcom_pcie_controller_reset(struct pci_dev *pdev, unsigned int hold_ms);
#else
static inline int qcom_pcie_controller_reset(struct pci_dev *pdev,
					       unsigned int hold_ms)
{
	return -ENODEV;
}
#endif

#endif /* _LINUX_PCIE_QCOM_H */
