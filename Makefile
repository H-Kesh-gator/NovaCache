# NovaCache — plain Makefile build (no CMake dependency, same as QuorumKV).
#
#   make            build bin/novacache_server and bin/novacache_cli
#   make test       build and run the unit tests
#   make clean      remove build artifacts

CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Iinclude
LDFLAGS  :=

SERVER_SRCS := src/main.cpp src/server.cpp src/event_loop.cpp src/resp.cpp \
               src/store.cpp src/pubsub.cpp src/aof.cpp src/commands.cpp src/replication.cpp
CLI_SRCS    := client/cli.cpp

BIN_DIR := bin

.PHONY: all clean test

all: $(BIN_DIR)/novacache_server $(BIN_DIR)/novacache_cli

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BIN_DIR)/novacache_server: $(SERVER_SRCS) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(SERVER_SRCS) -o $@ $(LDFLAGS)

$(BIN_DIR)/novacache_cli: $(CLI_SRCS) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(CLI_SRCS) -o $@ $(LDFLAGS)

$(BIN_DIR)/test_store: tests/test_store.cpp src/store.cpp | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) tests/test_store.cpp src/store.cpp -o $@ $(LDFLAGS)

$(BIN_DIR)/test_resp: tests/test_resp.cpp src/resp.cpp | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) tests/test_resp.cpp src/resp.cpp -o $@ $(LDFLAGS)

$(BIN_DIR)/test_aof: tests/test_aof.cpp src/aof.cpp src/resp.cpp src/store.cpp src/pubsub.cpp src/commands.cpp | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) tests/test_aof.cpp src/aof.cpp src/resp.cpp src/store.cpp src/pubsub.cpp src/commands.cpp -o $@ $(LDFLAGS)

test: $(BIN_DIR)/test_store $(BIN_DIR)/test_resp $(BIN_DIR)/test_aof
	$(BIN_DIR)/test_store
	$(BIN_DIR)/test_resp
	$(BIN_DIR)/test_aof

clean:
	rm -rf $(BIN_DIR)
