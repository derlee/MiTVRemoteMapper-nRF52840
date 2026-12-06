# Native tests for the platform-independent core. Needs only g++ (or clang++).
#   make -C test          build + run
#   make -C test asan     build + run with AddressSanitizer / UBSan
CXX ?= g++
SRC := ../firmware/RC003Bridge
CXXFLAGS := -std=c++11 -Wall -Wextra -Werror -I$(SRC)

test: test_keymap
	./test_keymap

test_keymap: test_keymap.cpp $(SRC)/keymap.cpp $(SRC)/keymap.h $(SRC)/config.h
	$(CXX) $(CXXFLAGS) -O1 -o $@ test_keymap.cpp $(SRC)/keymap.cpp

asan: test_keymap.cpp $(SRC)/keymap.cpp
	$(CXX) $(CXXFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=all -o test_keymap_asan test_keymap.cpp $(SRC)/keymap.cpp
	./test_keymap_asan

clean:
	rm -f test_keymap test_keymap_asan

.PHONY: test asan clean
