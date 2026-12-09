CC      = gcc
CFLAGS  = -std=c11 -Wall -Wextra -Werror -O2 -Iinclude
LDFLAGS =

CORE_SRCS = src/disk.c src/bitmap.c src/fs.c
APP_SRCS  = $(CORE_SRCS) src/shell.c src/main.c
TEST_SRCS = $(CORE_SRCS) tests/test_vfs.c

ifeq ($(OS),Windows_NT)
    EXE = .exe
    RM  = cmd /C del /Q /F
else
    EXE =
    RM  = rm -f
endif

TARGET      = minifs$(EXE)
TEST_TARGET = test_vfs$(EXE)

.PHONY: all test clean

all: $(TARGET)

$(TARGET): $(APP_SRCS) include/vfs.h
	$(CC) $(CFLAGS) $(APP_SRCS) -o $(TARGET) $(LDFLAGS)

$(TEST_TARGET): $(TEST_SRCS) include/vfs.h
	$(CC) $(CFLAGS) $(TEST_SRCS) -o $(TEST_TARGET) $(LDFLAGS)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

clean:
ifeq ($(OS),Windows_NT)
	@if exist $(TARGET) $(RM) $(TARGET)
	@if exist $(TEST_TARGET) $(RM) $(TEST_TARGET)
	@if exist *.o $(RM) *.o
	@if exist *.img $(RM) *.img
else
	$(RM) $(TARGET) $(TEST_TARGET) *.o *.img
endif
