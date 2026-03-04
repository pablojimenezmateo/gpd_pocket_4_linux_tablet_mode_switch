obj-m += gpd_pocket4_tablet_mode.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)
MODULE_NAME := gpd_pocket4_tablet_mode
SERVICE_NAME := gpd-pocket4-tablet-mode-kmod.service
MOD_INSTALL_DIR ?= /lib/modules/$(shell uname -r)/extra
SERVICE_INSTALL_DIR ?= /etc/systemd/system

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -rf .tmp_versions
	rm -f *.o *.ko *.mod *.mod.c *.mod.o modules.order Module.symvers
	rm -f .*.cmd ..*.cmd .module-common.o

install: all
	install -d "$(MOD_INSTALL_DIR)"
	install -m 0644 "$(MODULE_NAME).ko" "$(MOD_INSTALL_DIR)/$(MODULE_NAME).ko"
	depmod -a
	install -d "$(SERVICE_INSTALL_DIR)"
	install -m 0644 "$(SERVICE_NAME)" "$(SERVICE_INSTALL_DIR)/$(SERVICE_NAME)"
	systemctl daemon-reload
	@echo
	@echo "Installed module to $(MOD_INSTALL_DIR)/$(MODULE_NAME).ko"
	@echo "Installed service to $(SERVICE_INSTALL_DIR)/$(SERVICE_NAME)"
	@echo "Enable with: systemctl enable --now $(SERVICE_NAME)"

uninstall:
	-systemctl disable --now "$(SERVICE_NAME)"
	rm -f "$(MOD_INSTALL_DIR)/$(MODULE_NAME).ko"
	rm -f "$(SERVICE_INSTALL_DIR)/$(SERVICE_NAME)"
	depmod -a
	systemctl daemon-reload
	@echo
	@echo "Removed installed module and service."
