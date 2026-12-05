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
TARGET2 := tved
SRC     := src/ovv3.c src/engine.c
SRC2    := src/tved.c

ifeq ($(OS),Windows_NT)
  TARGET  := ovv3.exe
  TARGET2 := tved.exe
endif

all: $(TARGET) $(TARGET2)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS)

$(TARGET2): $(SRC2)
	$(CC) $(CFLAGS) -o $@ $(SRC2) $(LDFLAGS)

test: $(TARGET) $(TARGET2)
	./$(TARGET) version
	./$(TARGET2) version

clean:
	rm -f ovv3 ovv3.exe tved tved.exe

.PHONY: all test clean
