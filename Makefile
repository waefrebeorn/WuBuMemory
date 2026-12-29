CC ?= gcc
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Iinclude -D_POSIX_C_SOURCE=200809L
LDFLAGS ?=
LDLIBS ?= -lm

BUILD := build
OBJ := $(BUILD)/obj
BIN := $(BUILD)/wubumemory
LIB := $(BUILD)/libwubumemory.a

SRC := $(wildcard src/*.c)
LIB_SRC := $(filter-out src/main.c,$(SRC))
OBJS := $(patsubst src/%.c,$(OBJ)/%.o,$(LIB_SRC))
MAIN_OBJ := $(OBJ)/main.o
TEST_SRC := $(wildcard tests/test_*.c)
TEST_BIN := $(patsubst tests/%.c,$(BUILD)/%,$(TEST_SRC))

.PHONY: all clean test gate

all: $(BIN)

$(OBJ)/%.o: src/%.c | $(OBJ)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ):
	mkdir -p $(OBJ)

$(LIB): $(OBJS) | $(OBJ)
	ar rcs $@ $(OBJS)

$(BIN): $(LIB) $(MAIN_OBJ)
	$(CC) $(CFLAGS) $(MAIN_OBJ) $(LIB) $(LDFLAGS) $(LDLIBS) -o $@

$(BUILD)/test_%: tests/test_%.c $(LIB) | $(OBJ)
	$(CC) $(CFLAGS) $< $(LIB) $(LDFLAGS) $(LDLIBS) -o $@

test: $(TEST_BIN)
	@set -e; for t in $(TEST_BIN); do echo "== $$t"; "$$t"; done

gate: all test

clean:
	rm -rf $(BUILD)
