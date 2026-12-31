CC       ?= gcc
CFLAGS   += -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow
INCLUDES  = -Isrc -Ithird_party/cJSON
LDLIBS    = -lsqlite3 -lssl -lcrypto -lpthread -lm

BUILD_TYPE ?= debug
ifeq ($(BUILD_TYPE),debug)
	CFLAGS += -g -O0 -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(BUILD_TYPE),tsan)
    CFLAGS += -g -O1 -fsanitize=thread
else
    CFLAGS += -O2 -DNDEBUG
endif

BUILD := build/$(BUILD_TYPE)
SRC   := $(wildcard src/*.c src/handlers/*.c third_party/cJSON/*.c)
OBJ   := $(SRC:%.c=$(BUILD)/%.o)

all: $(BUILD)/uptimed

$(BUILD)/uptimed: $(OBJ)
	$(CC) $(CFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

-include $(OBJ:.o=.d)

run: all
	./$(BUILD)/uptimed

clean:
	rm -rf build

.PHONY: all run clean