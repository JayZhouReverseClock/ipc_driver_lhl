CC = gcc
CFLAGS = -Wall -Wextra -pthread
OUT_BIN_DIR = ../out/bin

all: $(OUT_BIN_DIR)/ipc_server $(OUT_BIN_DIR)/ipc_client

$(OUT_BIN_DIR)/ipc_server: ipc_server.c
	mkdir -p $(OUT_BIN_DIR)
	$(CC) $(CFLAGS) -o $(OUT_BIN_DIR)/ipc_server ipc_server.c

$(OUT_BIN_DIR)/ipc_client: ipc_client.c
	mkdir -p $(OUT_BIN_DIR)
	$(CC) $(CFLAGS) -o $(OUT_BIN_DIR)/ipc_client ipc_client.c

clean:
	rm -f $(OUT_BIN_DIR)/ipc_server $(OUT_BIN_DIR)/ipc_client
