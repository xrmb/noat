CXX := c:/msys64/ucrt64/bin/g++
CC  := c:/msys64/ucrt64/bin/gcc

MINHOOK_ROOT ?= ../../repos/minhook
MINHOOK_INC  := -I$(MINHOOK_ROOT)/include -I$(MINHOOK_ROOT)/src -I$(MINHOOK_ROOT)/src/hde
MINHOOK_SRC  := \
    $(MINHOOK_ROOT)/src/buffer.c \
    $(MINHOOK_ROOT)/src/hook.c \
    $(MINHOOK_ROOT)/src/trampoline.c \
    $(MINHOOK_ROOT)/src/hde/hde32.c \
    $(MINHOOK_ROOT)/src/hde/hde64.c

MINHOOK_OBJS := buffer.o hook.o trampoline.o hde32.o hde64.o

CFLAGS   := -O2 -Wall -Wextra -std=c11
CXXFLAGS := -O2 -Wall -Wextra -std=c++17

.PHONY: all clean

all: noat.dll noat.exe

noat.dll: noat_dll.o $(MINHOOK_OBJS)
	$(CXX) -shared -o $@ $^ -Wl,--dll -static-libgcc -static-libstdc++

noat.exe: noat_exe.o
	$(CXX) -o $@ $^ -municode -lpsapi

noat_dll.o: noat_dll.cpp
	$(CXX) $(CXXFLAGS) $(MINHOOK_INC) -c -o $@ $<

noat_exe.o: noat_exe.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $<

buffer.o: $(MINHOOK_ROOT)/src/buffer.c
	$(CC) $(CFLAGS) $(MINHOOK_INC) -c -o $@ $<

hook.o: $(MINHOOK_ROOT)/src/hook.c
	$(CC) $(CFLAGS) $(MINHOOK_INC) -c -o $@ $<

trampoline.o: $(MINHOOK_ROOT)/src/trampoline.c
	$(CC) $(CFLAGS) $(MINHOOK_INC) -c -o $@ $<

hde32.o: $(MINHOOK_ROOT)/src/hde/hde32.c
	$(CC) $(CFLAGS) $(MINHOOK_INC) -c -o $@ $<

hde64.o: $(MINHOOK_ROOT)/src/hde/hde64.c
	$(CC) $(CFLAGS) $(MINHOOK_INC) -c -o $@ $<

clean:
	rm -f noat.dll noat.exe *.o
