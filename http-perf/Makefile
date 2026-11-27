CURL_PREFIX ?= /home/guangguang/curl/curl/build
CURL_CONFIG ?= $(CURL_PREFIX)/bin/curl-config

CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -D_GNU_SOURCE -Wall -Wextra -pthread
CPPFLAGS += -I$(CURL_PREFIX)/include
CPPFLAGS += $(shell $(CURL_CONFIG) --cflags)
LDFLAGS += -Wl,-rpath,$(CURL_PREFIX)/lib
LDLIBS += $(shell $(CURL_CONFIG) --libs) -pthread -lm

TARGET = build/http-perf
SRCS = src/main.c src/bench.c src/stats.c src/report.c
OBJS = $(SRCS:src/%.c=build/%.o)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

build/%.o: src/%.c src/http_perf.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

clean:
	rm -rf build

print-config:
	@echo "CURL_PREFIX=$(CURL_PREFIX)"
	@echo "CURL_CONFIG=$(CURL_CONFIG)"
	@echo "CURL_CFLAGS=$(shell $(CURL_CONFIG) --cflags)"
	@echo "CURL_LIBS=$(shell $(CURL_CONFIG) --libs)"
