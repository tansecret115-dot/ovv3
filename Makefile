# ovv3 - simple Makefile for Linux/macOS/MinGW
# Usage: make          (build)
#        make test     (smoke test)
#        make clean

CC      ?= cc
CFLAGS  ?= -O2
CFLAGS  += -std=c11 -Wall -Wextra
LDFLAGS ?=
ifeq ($(OS),Windows_NT)
else
  LDFLAGS += -lm
endif

TARGET  := ovv3
SRC     := src/ovv3.c src/engine.c

ifeq ($(OS),Windows_NT)
  TARGET := ovv3.exe
endif

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS)

test: $(TARGET)
	./$(TARGET) version

clean:
	rm -f ovv3 ovv3.exe

.PHONY: all test clean
