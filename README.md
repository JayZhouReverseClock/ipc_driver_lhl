# IPC_Driver

A lightweight custom Linux out-of-tree kernel driver for fast zero-copy local IPC (similar to Android Binder's driver-level mechanics).

## Usage

### 1. Build the Kernel Module
Compile the driver against your running kernel headers:
```bash
make
```

### 2. Load the Module
Insert the compiled kernel module:
```bash
sudo insmod lhl_ipc.ko
```

### 3. Configure Permissions
Grant read and write permissions to user-space processes:
```bash
sudo chmod 666 /dev/lhl_ipc
```

### 4. Unload the Module
Unload the driver when finished:
```bash
sudo rmmod lhl_ipc
```
