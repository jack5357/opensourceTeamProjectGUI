
CC = gcc
CFLAGS = -Wall -Wextra -Iinclude
GTK_FLAGS = $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS = $(shell pkg-config --libs gtk+-3.0)
THREAD = -pthread

BIN = bin
BUILD = build

all: server client

$(BIN) $(BUILD):
	mkdir -p $(BIN) $(BUILD)

server: $(BUILD)/server.o | $(BIN)
	$(CC) $^ -o $(BIN)/server $(THREAD)

client: $(BUILD)/client.o | $(BIN)
	$(CC) $^ -o $(BIN)/client $(GTK_LIBS) $(THREAD)

$(BUILD)/server.o: src/server.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/client.o: src/client.c | $(BUILD)
	$(CC) $(CFLAGS) $(GTK_FLAGS) -c $< -o $@

clean:
	rm -rf $(BIN) $(BUILD)

.PHONY: all server client clean

