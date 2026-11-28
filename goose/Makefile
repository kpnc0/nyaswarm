GOOSE ?= /usr/bin/goose
GOOSE_HOME ?= /tmp/goose_home
BUILD_DIR := build
BIN := $(BUILD_DIR)/nyaswarm-goose
TEST_BIN := $(BUILD_DIR)/test_nyaswarm

.PHONY: all clean check test

all: $(BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

check:
	GOOSE_HOME=$(GOOSE_HOME) $(GOOSE) check main.goose
	GOOSE_HOME=$(GOOSE_HOME) $(GOOSE) check test_nyaswarm.goose

$(BIN): $(BUILD_DIR) main.goose main.build nya_posix.c nya_buf.goose nya_json.goose nya_store.goose nya_config.goose nya_provider.goose nya_tools.goose nya_tui.goose
	GOOSE_HOME=$(GOOSE_HOME) $(GOOSE) build main.goose -o $(BIN)

$(TEST_BIN): $(BUILD_DIR) test_nyaswarm.goose test_nyaswarm.build nya_posix.c nya_buf.goose nya_json.goose nya_store.goose nya_config.goose nya_provider.goose nya_tools.goose
	GOOSE_HOME=$(GOOSE_HOME) $(GOOSE) build test_nyaswarm.goose -o $(TEST_BIN)

test: $(TEST_BIN)
	@python3 run_tests.py ./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)
