# ovv3 - simple Makefile for Linux/macOS/MinGW
# Usage: make          (build)
#        make test     (smoke test)
#        make clean

CC      ?= cc
CFLAGS  ?= -O2
CFLAGS  += -std=c11 -Wall -Wextra
LDFLAGS ?=

TARGET  := ovv3
SRC     := src/ovv3.c

ifeq ($(OS),Windows_NT)
  TARGET := ovv3.exe
endif

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

test: $(TARGET)
	./$(TARGET) version

clean:
	rm -f ovv3 ovv3.exe

.PHONY: all test clean
