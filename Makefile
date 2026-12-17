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

SRCS := platform/host.cpp \
        platform/sidecar_loader.cpp \
        platform/macos/entry_macos.mm \
        patch/registry.cpp \
        patch/batch/batch_patch.cpp \
        patch/fps_unlock/fps_unlock_patch.cpp

ANIM_SRCS := platform/macos/binary_hook_macos.cpp \
             patch/anim_interp/anim_interp_patch.cpp

.PHONY: all test clean

all: $(DYLIB) $(ANIM_DYLIB) $(TEST_BIN) $(TEST_ANIM_BIN) $(TEST_CONFIG_BIN)

$(DYLIB): $(SRCS) platform/gl_api.h platform/host.h platform/config_parse.h platform/plugin_api.h platform/sidecar_loader.h patch/registry.h patch/batch/batch_patch.h patch/batch/v4_atlases.h patch/batch/dxt5_atlas_alloc.h patch/fps_unlock/fps_unlock_patch.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -fPIC $(SRCS) -o $@ $(LDFLAGS)

$(ANIM_DYLIB): $(ANIM_SRCS) platform/binary_hook.h platform/plugin_api.h patch/anim_interp/anim_interp_math.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -fPIC $(ANIM_SRCS) -o $@ $(ANIM_LDFLAGS)

$(TEST_BIN): patch/batch/test_batch_math.cpp patch/batch/dxt5_atlas_alloc.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(TEST_ANIM_BIN): patch/anim_interp/test_anim_interp.cpp patch/anim_interp/anim_interp_math.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(TEST_CONFIG_BIN): platform/test_host_config.cpp platform/config_parse.h
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

test: $(TEST_BIN) $(TEST_ANIM_BIN) $(TEST_CONFIG_BIN)
	./$(TEST_BIN)
	./$(TEST_ANIM_BIN)
	./$(TEST_CONFIG_BIN)

clean:
	rm -rf $(BUILD_DIR)
