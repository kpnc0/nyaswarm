CC := gcc
CFLAGS := -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -O2 -Iinclude
LDFLAGS := -lm

CORE_SRCS := csrc/nya_buf.c csrc/nya_json.c csrc/nya_store.c csrc/nya_config.c csrc/nya_http.c csrc/nya_provider.c csrc/nya_tools.c
TUI_SRCS := csrc/nya_tui.c csrc/main.c

CORE_OBJS := $(patsubst csrc/%.c,build/obj/%.o,$(CORE_SRCS))
ALL_OBJS := $(patsubst csrc/%.c,build/obj/%.o,$(CORE_SRCS) $(TUI_SRCS))

TARGET := build/nyaswarm
TEST_BIN := build/test_nyaswarm

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(ALL_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

build/obj/%.o: csrc/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(TEST_BIN): tests/test_nyaswarm.c $(CORE_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test: $(TARGET) $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf build
