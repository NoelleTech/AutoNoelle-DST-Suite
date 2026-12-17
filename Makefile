CXX := clang++
ARCH := -arch x86_64
CXXFLAGS := $(ARCH) -std=c++17 -O2 -Wall -Wextra -DGL_SILENCE_DEPRECATION
LDFLAGS := $(ARCH) -shared -framework OpenGL -lobjc -Wl,-undefined,dynamic_lookup
ANIM_LDFLAGS := $(ARCH) -shared

BUILD_DIR := build
DYLIB := $(BUILD_DIR)/libdst_batch.dylib
ANIM_DYLIB := $(BUILD_DIR)/libdst_anim_interp.dylib
TEST_BIN := $(BUILD_DIR)/test_batch_math
TEST_ANIM_BIN := $(BUILD_DIR)/test_anim_interp
TEST_CONFIG_BIN := $(BUILD_DIR)/test_host_config

SRCS := src/platform/host.cpp \
        src/platform/sidecar_loader.cpp \
        src/platform/macos/entry_macos.mm \
        src/batch/registry.cpp \
        src/batch/batch_patch.cpp \
        src/batch/engine_opt_patch.cpp

ANIM_SRCS := src/platform/macos/binary_hook_macos.cpp \
             archive/anim_interp/anim_interp_patch.cpp

.PHONY: all test clean

all: $(DYLIB) $(ANIM_DYLIB) $(TEST_BIN) $(TEST_ANIM_BIN) $(TEST_CONFIG_BIN)

$(DYLIB): $(SRCS) src/platform/gl_api.h src/platform/host.h src/platform/config_parse.h src/platform/plugin_api.h src/platform/sidecar_loader.h src/batch/registry.h src/batch/batch_patch.h src/batch/engine_opt_patch.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -fPIC $(SRCS) -o $@ $(LDFLAGS)

$(ANIM_DYLIB): $(ANIM_SRCS) src/platform/binary_hook.h src/platform/plugin_api.h archive/anim_interp/anim_interp_math.h archive/anim_interp/anim_interp_win64_resolver.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -fPIC $(ANIM_SRCS) -o $@ $(ANIM_LDFLAGS)

$(TEST_BIN): tests/test_batch_math.cpp archive/batch_v4/dxt5_atlas_alloc.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(TEST_ANIM_BIN): tests/test_anim_interp.cpp archive/anim_interp/anim_interp_math.h archive/anim_interp/anim_interp_win64_resolver.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(TEST_CONFIG_BIN): tests/test_host_config.cpp src/platform/config_parse.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

test: $(TEST_BIN) $(TEST_ANIM_BIN) $(TEST_CONFIG_BIN)
	./$(TEST_BIN)
	./$(TEST_ANIM_BIN)
	./$(TEST_CONFIG_BIN)

clean:
	rm -rf $(BUILD_DIR)
