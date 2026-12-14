CC ?= gcc
AR ?= ar
CPPFLAGS ?= -D_POSIX_C_SOURCE=200809L -Iinclude
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic
LDLIBS ?= -pthread
ifeq ($(shell uname -s),Linux)
LDLIBS += -lrt
endif
BUILD := build
BIN := bin
LIB := lib/libticketcommon.a
COMMON_OBJS := $(BUILD)/protocol.o $(BUILD)/socket_utils.o $(BUILD)/logger.o
SERVER_OBJS := $(BUILD)/server_main.o $(BUILD)/booking.o $(BUILD)/connection.o $(BUILD)/epoll.o
CLIENT_OBJS := $(BUILD)/client_main.o
.PHONY: all client server test test-io clean debug benchmark demo scaling compare
all: $(BIN)/server $(BIN)/client
client: $(BIN)/client
server: $(BIN)/server
$(BUILD) $(BIN) lib results:
	mkdir -p $@
$(BUILD)/%.o: common/%.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/server_main.o: server/main.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/booking.o $(BUILD)/connection.o $(BUILD)/epoll.o: $(BUILD)/%.o: server/%.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/client_main.o: client/main.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(LIB): $(COMMON_OBJS) | lib
	$(AR) rcs $@ $^
$(BIN)/server: $(SERVER_OBJS) $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
$(BIN)/client: $(CLIENT_OBJS) $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
$(BUILD)/test_protocol.o $(BUILD)/test_connection.o: $(BUILD)/%.o: tests/%.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/test_booking.o: tests/test_booking.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/test_timeout.o: tests/test_timeout.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BIN)/test_protocol: $(BUILD)/test_protocol.o $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
$(BIN)/test_booking: $(BUILD)/test_booking.o $(BUILD)/booking.o $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
$(BIN)/test_timeout: $(BUILD)/test_timeout.o $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
$(BIN)/test_connection: $(BUILD)/test_connection.o $(BUILD)/connection.o $(LIB) | $(BIN)
	$(CC) $(CFLAGS) $^ $(LDLIBS) -o $@
test-io: $(BIN)/test_protocol $(BIN)/test_connection
	./bin/test_protocol
	./bin/test_connection
test: all test-io $(BIN)/test_booking $(BIN)/test_timeout
	./bin/test_booking
	bash tests/test_concurrency.sh blocking
	bash tests/test_concurrency.sh epoll
debug: CFLAGS := -std=c11 -O0 -g3 -Wall -Wextra -Wpedantic
debug: clean all
benchmark: all
	bash scripts/run_benchmark.sh
IO ?= blocking
scaling: all
	bash scripts/run_scaling.sh "$(IO)"
compare: all
	bash scripts/run_scaling.sh both
demo: all test-io
	bash scripts/run_demo.sh
clean:
	rm -rf $(BUILD) $(BIN) lib

-include $(wildcard $(BUILD)/*.d)
