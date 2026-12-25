CXXFLAGS ?= -O2
FLAGS = -std=c++20 -Wall -Wextra -Wpedantic -Wshadow -Wconversion
LIBRARY = src/timestamp.cpp src/log_slice.cpp
HEADERS = $(wildcard src/*.h)

# With Apple's compiler on macOS 26, even an empty program hangs when built with the address
# sanitizer. There the tests use the library's own bounds checks instead. CI uses both sanitizers.
ifeq ($(shell uname),Darwin)
CHECKS = -fsanitize=undefined -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG
else
CHECKS = -fsanitize=address,undefined -D_GLIBCXX_ASSERTIONS
endif

build/log-slice: src/main.cpp $(LIBRARY) $(HEADERS) | build
	$(CXX) $(FLAGS) $(CXXFLAGS) -o $@ src/main.cpp $(LIBRARY)

build/test: tests/test.cpp $(LIBRARY) $(HEADERS) | build
	$(CXX) $(FLAGS) -Werror -O1 -g $(CHECKS) -fno-sanitize-recover=all -o $@ tests/test.cpp $(LIBRARY)

build/make-log: bench/make_log.cpp | build
	$(CXX) $(FLAGS) $(CXXFLAGS) -o $@ bench/make_log.cpp

build:
	mkdir -p build

.PHONY: test bench clean
test: build/test build/log-slice
	./build/test
	sh tests/cli.sh

bench: build/log-slice build/make-log
	python3 bench/bench.py

clean:
	rm -rf build
