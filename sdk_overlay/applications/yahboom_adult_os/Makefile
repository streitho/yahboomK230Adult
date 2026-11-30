# Kendryte k230_rtos_sdk Application Makefile for yahboomK230Adult
include ../mkenv.mk
include $(SDK_RTSMART_SRC_DIR)/libs/mk/toolchain_riscv64_musl.mk

DIR   := $(shell basename `pwd`)
BUILD := $(SDK_APPS_BUILD_DIR)/$(DIR)
BIN   := $(SDK_APPS_IMAGE_DIR)/$(DIR)

SRC_DIRS := . core hal net ui
SRCS := $(shell find $(SRC_DIRS) -maxdepth 1 -type f -name "*.cpp" ! -name "hal_host_sim.cpp")
OBJS := $(addprefix $(BUILD)/, $(addsuffix .o, $(basename $(notdir $(SRCS)))))
DEPS := $(OBJS:.o=.d)
OBJ_DIRS := $(sort $(dir $(OBJS) $(BIN)))

include $(SDK_RTSMART_SRC_DIR)/libs/mk/libmpp.mk
include $(SDK_RTSMART_SRC_DIR)/libs/mk/libopencv.mk
include $(SDK_RTSMART_SRC_DIR)/libs/mk/libnncase.mk
include $(SDK_RTSMART_SRC_DIR)/libs/mk/librtsmart_hal.mk
include $(SDK_RTSMART_SRC_DIR)/libs/mk/lib3rdparty.mk

C_CXX_FLAGS := -fopenmp -march=rv64imafdcv -mabi=lp64d -mcmodel=medany -O2 -DK230_TARGET
C_CXX_FLAGS += -I. -Icore -Ihal -Inet -Iui $(LIB_CFLAGS) -I$(SDK_SRC_ROOT_DIR)/include -include "generated/autoconf.h"
C_CXX_FLAGS += -Wall -Wextra -ffunction-sections -fdata-sections

CXX_FLAGS := $(C_CXX_FLAGS) -std=c++20
LDFLAGS   := -T $(SDK_RTSMART_SRC_DIR)/libs/mk/link.lds --static -Wl,--gc-sections $(LIB_LDFLAGS)

.PHONY: all clean distclean .FORCE

all: $(BIN)
	@$(ECHO) [BUILD] applications $(DIR) done.

$(BIN): $(OBJS) .FORCE | $(OBJ_DIRS)
	@echo "[LD] $@"
	$(Q)$(CXX) $(CXX_FLAGS) $(OBJS) $(LDFLAGS) -o $@
	$(Q)$(STRIP) $@

vpath %.cpp $(SRC_DIRS)
$(BUILD)/%.o: %.cpp | $(OBJ_DIRS)
	@echo "[CXX] $@"
	$(Q)$(CXX) $(CXX_FLAGS) -MD -MP -MF $(@:.o=.d) -c $< -o $@

$(OBJ_DIRS):
	$(Q)mkdir -p $@

clean:
	@rm -rf $(BIN)

distclean: clean
	@rm -rf $(BUILD)

-include $(DEPS)
