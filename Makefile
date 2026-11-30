CXX ?= clang++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -pthread -Ifirmware
LDFLAGS  := -pthread

BUILD_DIR := build

CORE_SRCS := \
	firmware/core/ai2d_pipeline.cpp \
	firmware/core/model_manifest.cpp \
	firmware/core/postprocess.cpp \
	firmware/ui/pro_ui.cpp \
	firmware/net/streamer.cpp \
	firmware/hal/hal_host_sim.cpp

CORE_OBJS := $(patsubst firmware/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))

.PHONY: all test clean run-sim

all: $(BUILD_DIR)/yahboom_adult_os

$(BUILD_DIR)/%.o: firmware/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/yahboom_adult_os: $(CORE_OBJS) $(BUILD_DIR)/main.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD_DIR)/test_core: $(CORE_OBJS) tests/test_core.cpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

test: $(BUILD_DIR)/test_core $(BUILD_DIR)/yahboom_adult_os
	./$(BUILD_DIR)/test_core

run-sim: $(BUILD_DIR)/yahboom_adult_os
	./$(BUILD_DIR)/yahboom_adult_os --port 8080

clean:
	rm -rf $(BUILD_DIR)
