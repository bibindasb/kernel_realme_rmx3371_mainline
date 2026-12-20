obj-$(CONFIG_MHI_BUS) += mhi.o
mhi-y := init.o main.o pm.o boot.o
mhi-$(CONFIG_MHI_BUS_DEBUG) += debugfs.o

obj-$(CONFIG_MHI_BUS_PCI_GENERIC) += mhi_pci_generic.o
mhi_pci_generic-y += pci_generic.o

obj-$(CONFIG_MHI_BUS_SAHARA) += mhi_sahara.o
mhi_sahara-y := sahara.o

# DEBUG
ccflags-y += -DDEBUG

obj-$(CONFIG_MHI_BUS_SATELLITE) += mhi_satellite.o
mhi_satellite-y += satellite.o
