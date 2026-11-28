CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -I../include
GOOSE ?= /usr/bin/goose
GOOSE_HOME ?= /tmp/goose_home
BUILD_DIR := build

C_SRCS := bench_c.c ../csrc/nya_buf.c ../csrc/nya_json.c ../csrc/nya_store.c ../csrc/nya_config.c
BENCH_C := $(BUILD_DIR)/bench_c
BENCH_GOOSE := $(BUILD_DIR)/bench_goose

.PHONY: all clean run

all: $(BENCH_C) $(BENCH_GOOSE)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BENCH_C): $(BUILD_DIR) $(C_SRCS)
	$(CC) $(CFLAGS) $(C_SRCS) -o $(BENCH_C)

$(BENCH_GOOSE): $(BUILD_DIR) bench_goose.goose bench_goose.build ../goose/*.goose ../goose/nya_posix.c
	GOOSE_HOME=$(GOOSE_HOME) $(GOOSE) build bench_goose.goose -o $(BENCH_GOOSE)

run: all
	@python3 run_benchmarks.py

clean:
	rm -rf $(BUILD_DIR)
