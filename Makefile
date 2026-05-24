obj-m := lhl_ipc.o
lhl_ipc-objs := ipc_main.o ipc_ioctl.o ipc_mmap.o ipc_service.o ipc_memory.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

OUT_DIR := $(PWD)/out
KO_DIR := $(OUT_DIR)/ko
OBJ_DIR := $(OUT_DIR)/obj
TMP_DIR := $(OUT_DIR)/tmp

default:
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	mkdir -p $(KO_DIR) $(OBJ_DIR) $(TMP_DIR)
	@if [ -f lhl_ipc.ko ]; then mv lhl_ipc.ko $(KO_DIR)/; fi
	@mv *.o *.mod $(OBJ_DIR)/ 2>/dev/null || true
	@mv *.mod.c modules.order Module.symvers $(TMP_DIR)/ 2>/dev/null || true
	@mv .*.cmd $(TMP_DIR)/ 2>/dev/null || true

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -rf $(OUT_DIR)
