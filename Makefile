obj-m := camera_drv.o
KERNEL_DIR := /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

all:
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) clean

load:
	sudo insmod camera_drv.ko

unload:
	sudo rmmod camera_drv

log:
	sudo dmesg | tail -20

info:
	lsmod | grep camera_drv || echo "chua load"
	ls -la /dev/video* 2>/dev/null || echo "chua co /dev/video*"

.PHONY: all clean load unload log info
