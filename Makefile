CXX := clang++
ARCH := -arch x86_64
CXXFLAGS := $(ARCH) -std=c++17 -O2 -Wall -Wextra -DGL_SILENCE_DEPRECATION
LDFLAGS := $(ARCH) -shared -framework OpenGL -lobjc -Wl,-undefined,dynamic_lookup

PATCH_DIR := patch
DYLIB := $(PATCH_DIR)/libdst_batch.dylib
TEST_BIN := $(PATCH_DIR)/test_batch_math

.PHONY: all test clean

all: $(DYLIB) $(TEST_BIN)

$(DYLIB): $(PATCH_DIR)/dst_batch.cpp
	$(CXX) $(CXXFLAGS) -fPIC $< -o $@ $(LDFLAGS)

$(TEST_BIN): $(PATCH_DIR)/test_batch_math.cpp
	$(CXX) $(CXXFLAGS) $< -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -f $(DYLIB) $(TEST_BIN)
