# Build:              make
# Build with checks:  make asan   (finds memory bugs; slower)
# Remove the binary:  make clean

CXX      := g++
CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic -g
SRC      := $(wildcard src/*.cpp)
BIN      := mini

$(BIN): $(SRC)
	$(CXX) $(CXXFLAGS) $(SRC) -o $(BIN)

asan: $(SRC)
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined $(SRC) -o $(BIN)

clean:
	rm -f $(BIN)

.PHONY: asan clean