CXX := clang++
ARCH := -arch x86_64
CXXFLAGS := $(ARCH) -std=c++17 -O2 -Wall -Wextra -DGL_SILENCE_DEPRECATION
LDFLAGS := $(ARCH) -shared -framework OpenGL -lobjc -Wl,-undefined,dynamic_lookup

.PHONY: all test clean

all: libdst_batch.dylib test_batch_math

libdst_batch.dylib: dst_batch.cpp
	$(CXX) $(CXXFLAGS) -fPIC $< -o $@ $(LDFLAGS)

test_batch_math: test_batch_math.cpp
	$(CXX) $(CXXFLAGS) $< -o $@

test: test_batch_math
	./test_batch_math

clean:
	rm -f libdst_batch.dylib test_batch_math
